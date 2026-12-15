#include "IndexBuilder.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numeric>
#include <stdexcept>

#include "Text.h"

namespace minisearchturbo {

namespace {

[[noreturn]] void fail(const std::string& message) {
  throw std::invalid_argument("MiniSearch: " + message);
}

/** The vectors a frozen in-memory index points to */
struct OwnedStorage {
  std::vector<double> averageFieldLength;
  std::vector<uint8_t> alive;
  std::vector<uint64_t> idOffsets;
  std::string idBlob;
  std::vector<uint64_t> storedOffsets;
  std::string storedBlob;
  std::vector<uint32_t> fieldLengths;
  std::vector<uint64_t> termOffsets;
  std::string termBlob;
  std::vector<uint64_t> postingOffsets;
  std::vector<uint32_t> postingSlots;
  std::vector<uint32_t> postingFrequencies;
  std::vector<uint16_t> postingFields;
};

template <typename T>
Span<T> spanOf(const std::vector<T>& vector) {
  return {vector.data(), vector.size()};
}

Span<char> spanOf(const std::string& text) {
  return {text.data(), text.size()};
}

// Short ids are allocated densely: a serialized index whose ids go beyond this is refused, not allocated
constexpr uint32_t kMaxSlots = 1u << 24;

uint32_t parseShortId(const std::string& key) {
  char* end = nullptr;
  const unsigned long value = std::strtoul(key.c_str(), &end, 10);
  if (key.empty() || end == nullptr || *end != '\0' || value > 0xFFFFFFF0UL) {
    fail("invalid short document id \"" + key + "\" in the serialized index");
  }
  return static_cast<uint32_t>(value);
}

/** A non-negative integer of the serialized index, checked before any conversion */
uint32_t readInteger(const JsonValue* value, const char* name, double maximum = 4294967295.0) {
  if (value == nullptr || !value->isNumber()) {
    fail(std::string("invalid \"") + name + "\" in the serialized index");
  }
  const double number = value->asNumber();
  if (!(number >= 0) || number > maximum || std::floor(number) != number) {
    fail(std::string("invalid \"") + name + "\" in the serialized index");
  }
  return static_cast<uint32_t>(number);
}

} // namespace

const JsonValue* JsonDocument::field(std::string_view name) const {
  if (extraFields_ != nullptr) {
    if (const JsonValue* value = extraFields_->find(name)) {
      return value;
    }
  }
  return object_.find(name);
}

IndexBuilder::IndexBuilder(const IndexOptions& options)
    : options_(options), fieldNames_(options.fields), averageFieldLength_(options.fields.size(), 0) {
  mapOptionFields();
}

void IndexBuilder::mapOptionFields() {
  optionFieldIds_.clear();
  for (const auto& field : options_.fields) {
    const auto found = std::find(fieldNames_.begin(), fieldNames_.end(), field);
    if (found == fieldNames_.end()) {
      fail("loadJSON should be given the same options used when serializing the index");
    }
    optionFieldIds_.push_back(static_cast<uint16_t>(found - fieldNames_.begin()));
  }
}

void IndexBuilder::ensureSlots(size_t count) {
  if (count > kMaxSlots) {
    fail("too many documents");
  }
  if (slots_.size() < count) {
    slots_.resize(count);
    fieldLengths_.resize(count * fieldNames_.size(), kAbsentFieldLength);
  }
}

uint32_t IndexBuilder::newSlot(std::string idJson, std::string storedJson) {
  const uint32_t slot = nextId_;
  ensureSlots(static_cast<size_t>(slot) + 1);
  idToSlot_.emplace(idJson, slot);
  slots_[slot] = {std::move(idJson), std::move(storedJson), true};
  nextId_ += 1;
  return slot;
}

uint32_t IndexBuilder::termId(const std::string& term) {
  const auto [entry, isNew] = termIds_.emplace(term, static_cast<uint32_t>(terms_.size()));
  if (isNew) {
    terms_.push_back(&entry->first);
    postings_.emplace_back();
  }
  return entry->second;
}

void IndexBuilder::addPosting(const std::string& term, uint32_t slot, uint32_t frequency, uint16_t field) {
  postings_[termId(term)].push_back({slot, frequency, field});
}

void IndexBuilder::addFieldLength(uint32_t slot, size_t fieldId, uint32_t count, uint32_t length) {
  fieldLengths_[static_cast<size_t>(slot) * fieldNames_.size() + fieldId] = length;
  const double total = averageFieldLength_[fieldId] * count + length;
  averageFieldLength_[fieldId] = total / (count + 1);
}

void IndexBuilder::add(const DocumentSource& document) {
  const JsonValue* id = document.field(options_.idField);
  if (id == nullptr || id->isNull()) {
    fail("document does not have ID field \"" + options_.idField + "\"");
  }
  std::string idJson = toJson(*id);
  if (idToSlot_.count(idJson) != 0) {
    fail("duplicate ID " + stringifyField(*id));
  }

  std::string storedJson;
  if (!options_.storeFields.empty()) {
    storedJson.push_back('{');
    bool isFirst = true;
    for (const auto& name : options_.storeFields) {
      const JsonValue* value = document.field(name);
      if (value == nullptr) {
        continue;
      }
      if (!isFirst) {
        storedJson.push_back(',');
      }
      isFirst = false;
      writeJsonString(name, storedJson);
      storedJson.push_back(':');
      writeJson(*value, storedJson);
    }
    storedJson.push_back('}');
  }

  const uint32_t slot = newSlot(std::move(idJson), std::move(storedJson));
  documentCount_ += 1;

  // The fields of the options, as MiniSearch indexes them, whatever else a loaded index lists
  for (size_t option = 0; option < options_.fields.size(); ++option) {
    const uint16_t fieldId = optionFieldIds_[option];
    const JsonValue* value = document.field(options_.fields[option]);
    if (value == nullptr || value->isNull()) {
      continue;
    }
    const std::string text = stringifyField(*value);
    tokenize(text, tokens_);

    // new Set(tokens).size: raw tokens, the empty one included
    uniqueTokens_.assign(tokens_.begin(), tokens_.end());
    std::sort(uniqueTokens_.begin(), uniqueTokens_.end());
    const auto uniqueCount =
        static_cast<uint32_t>(std::unique(uniqueTokens_.begin(), uniqueTokens_.end()) - uniqueTokens_.begin());
    addFieldLength(slot, fieldId, documentCount_ - 1, uniqueCount);

    termFrequencies_.clear();
    std::vector<const std::string*> order;
    for (const auto token : tokens_) {
      std::string term = processTerm(token, options_.processTerm);
      if (term.empty()) {
        continue;
      }
      auto [entry, isNew] = termFrequencies_.emplace(std::move(term), 0);
      entry->second += 1;
      if (isNew) {
        order.push_back(&entry->first);
      }
    }
    for (const std::string* term : order) {
      addPosting(*term, slot, termFrequencies_[*term], fieldId);
    }
  }
}

void IndexBuilder::discard(std::string_view idJson) {
  const auto found = idToSlot_.find(std::string(idJson));
  if (found == idToSlot_.end()) {
    fail("cannot discard document with ID " + std::string(idJson) + ": it is not in the index");
  }
  const uint32_t slot = found->second;
  idToSlot_.erase(found);
  // The short id is never reused, as in MiniSearch, but the data of the document goes now
  Slot& entry = slots_[slot];
  entry.isAlive = false;
  std::string().swap(entry.idJson);
  std::string().swap(entry.storedJson);

  for (size_t fieldId = 0; fieldId < fieldNames_.size(); ++fieldId) {
    uint32_t& length = fieldLengths_[static_cast<size_t>(slot) * fieldNames_.size() + fieldId];
    if (length == kAbsentFieldLength) {
      continue;
    }
    // A null length read from JSON counts as 0, as JavaScript's (avg * count - null) does
    const double removed = length == kNullFieldLength ? 0 : length;
    if (documentCount_ == 1) {
      averageFieldLength_[fieldId] = 0;
    } else {
      const double total = averageFieldLength_[fieldId] * documentCount_ - removed;
      averageFieldLength_[fieldId] = total / (documentCount_ - 1);
    }
    length = kAbsentFieldLength;
  }

  documentCount_ -= 1;
  dirtCount_ += 1;
}

bool IndexBuilder::has(std::string_view idJson) const {
  return idToSlot_.count(std::string(idJson)) != 0;
}

std::optional<std::string> IndexBuilder::storedJson(std::string_view idJson) const {
  const auto found = idToSlot_.find(std::string(idJson));
  if (found == idToSlot_.end()) {
    return std::nullopt;
  }
  return slots_[found->second].storedJson;
}

void IndexBuilder::vacuum() {
  for (auto& termPostings : postings_) {
    termPostings.erase(
        std::remove_if(
            termPostings.begin(),
            termPostings.end(),
            [this](const Posting& posting) { return !slots_[posting.slot].isAlive; }),
        termPostings.end());
    termPostings.shrink_to_fit();
  }
  dirtCount_ = 0;
}

void IndexBuilder::clear() {
  fieldNames_ = options_.fields;
  mapOptionFields();
  slots_.clear();
  fieldLengths_.clear();
  averageFieldLength_.assign(fieldNames_.size(), 0);
  idToSlot_.clear();
  termIds_.clear();
  terms_.clear();
  postings_.clear();
  nextId_ = 0;
  documentCount_ = 0;
  dirtCount_ = 0;
}

std::shared_ptr<const IndexData> IndexBuilder::freeze() const {
  auto storage = std::make_shared<OwnedStorage>();
  const size_t slotCount = slots_.size();

  storage->averageFieldLength = averageFieldLength_;
  storage->alive.resize(slotCount);
  storage->idOffsets.reserve(slotCount + 1);
  storage->storedOffsets.reserve(slotCount + 1);
  storage->idOffsets.push_back(0);
  storage->storedOffsets.push_back(0);
  for (size_t slot = 0; slot < slotCount; ++slot) {
    const Slot& entry = slots_[slot];
    storage->alive[slot] = entry.isAlive ? 1 : 0;
    if (entry.isAlive) {
      storage->idBlob.append(entry.idJson);
      storage->storedBlob.append(entry.storedJson);
    }
    storage->idOffsets.push_back(storage->idBlob.size());
    storage->storedOffsets.push_back(storage->storedBlob.size());
  }
  storage->fieldLengths = fieldLengths_;

  std::vector<uint32_t> order(terms_.size());
  std::iota(order.begin(), order.end(), 0);
  std::sort(order.begin(), order.end(), [this](uint32_t a, uint32_t b) { return *terms_[a] < *terms_[b]; });

  storage->termOffsets.push_back(0);
  storage->postingOffsets.push_back(0);
  std::vector<Posting> termPostings;
  for (const uint32_t id : order) {
    termPostings.clear();
    for (const Posting& posting : postings_[id]) {
      if (slots_[posting.slot].isAlive) {
        termPostings.push_back(posting);
      }
    }
    if (termPostings.empty()) {
      continue;
    }
    std::stable_sort(termPostings.begin(), termPostings.end(), [](const Posting& a, const Posting& b) {
      return a.field != b.field ? a.field < b.field : a.slot < b.slot;
    });
    storage->termBlob.append(*terms_[id]);
    storage->termOffsets.push_back(storage->termBlob.size());
    for (const Posting& posting : termPostings) {
      storage->postingSlots.push_back(posting.slot);
      storage->postingFrequencies.push_back(posting.frequency);
      storage->postingFields.push_back(posting.field);
    }
    storage->postingOffsets.push_back(storage->postingSlots.size());
  }

  auto data = std::make_shared<IndexData>();
  data->fieldNames = fieldNames_;
  data->storeFields = options_.storeFields;
  data->processTerm = options_.processTerm;
  data->idField = options_.idField;
  data->slotCount = static_cast<uint32_t>(slotCount);
  data->nextId = nextId_;
  data->documentCount = documentCount_;
  data->dirtCount = dirtCount_;
  data->averageFieldLength = spanOf(storage->averageFieldLength);
  data->alive = spanOf(storage->alive);
  data->idOffsets = spanOf(storage->idOffsets);
  data->idBlob = spanOf(storage->idBlob);
  data->storedOffsets = spanOf(storage->storedOffsets);
  data->storedBlob = spanOf(storage->storedBlob);
  data->fieldLengths = spanOf(storage->fieldLengths);
  data->termOffsets = spanOf(storage->termOffsets);
  data->termBlob = spanOf(storage->termBlob);
  data->postingOffsets = spanOf(storage->postingOffsets);
  data->postingSlots = spanOf(storage->postingSlots);
  data->postingFrequencies = spanOf(storage->postingFrequencies);
  data->postingFields = spanOf(storage->postingFields);
  data->storage = std::move(storage);
  return data;
}

void IndexBuilder::thaw(const IndexData& data) {
  clear();
  fieldNames_ = data.fieldNames;
  mapOptionFields();
  averageFieldLength_.assign(data.averageFieldLength.begin(), data.averageFieldLength.end());
  slots_.reserve(data.slotCount);
  for (uint32_t slot = 0; slot < data.slotCount; ++slot) {
    const bool isAlive = data.alive[slot] != 0;
    slots_.push_back({std::string(data.idJson(slot)), std::string(data.storedJson(slot)), isAlive});
    if (isAlive) {
      idToSlot_.emplace(slots_.back().idJson, slot);
    }
  }
  fieldLengths_.assign(data.fieldLengths.begin(), data.fieldLengths.end());
  const size_t termCount = data.termCount();
  termIds_.reserve(termCount);
  for (size_t index = 0; index < termCount; ++index) {
    const uint32_t id = termId(std::string(data.term(index)));
    auto& termPostings = postings_[id];
    for (uint64_t at = data.postingOffsets[index]; at < data.postingOffsets[index + 1]; ++at) {
      termPostings.push_back({data.postingSlots[at], data.postingFrequencies[at], data.postingFields[at]});
    }
    // Back to the order documents were added in, field by field
    std::stable_sort(termPostings.begin(), termPostings.end(), [](const Posting& a, const Posting& b) {
      return a.slot < b.slot;
    });
  }
  nextId_ = std::max(data.nextId, data.slotCount);
  documentCount_ = data.documentCount;
  dirtCount_ = data.dirtCount;
}

void IndexBuilder::loadMiniSearchJson(const JsonValue& json) {
  if (!json.isObject()) {
    fail("the serialized index must be an object");
  }
  const JsonValue* version = json.find("serializationVersion");
  const double serializationVersion = version != nullptr && version->isNumber() ? version->asNumber() : 0;
  if (serializationVersion != 1 && serializationVersion != 2) {
    fail("cannot deserialize an index created with an incompatible version");
  }
  clear();

  // Field ids come from the serialized index, the field names from the options
  const JsonValue* fieldIds = json.find("fieldIds");
  if (fieldIds == nullptr || !fieldIds->isObject() || fieldIds->members().size() > 0xFFFF) {
    fail("invalid \"fieldIds\" in the serialized index");
  }
  std::vector<std::string> names(fieldIds->members().size());
  for (const auto& [name, id] : fieldIds->members()) {
    const uint32_t fieldId = readInteger(&id, "fieldIds", static_cast<double>(names.size()) - 1);
    names[fieldId] = name;
  }
  fieldNames_ = names;
  mapOptionFields();
  averageFieldLength_.assign(fieldNames_.size(), 0);
  if (const JsonValue* average = json.find("averageFieldLength"); average != nullptr && average->isArray()) {
    for (size_t i = 0; i < average->items().size() && i < fieldNames_.size(); ++i) {
      const JsonValue& item = average->items()[i];
      averageFieldLength_[i] = item.isNumber() ? item.asNumber() : 0;
    }
  }

  // Slots up to the last document in the index: the discarded ones after it need no memory
  const uint32_t nextId = readInteger(json.find("nextId"), "nextId", 0xFFFFFFF0);
  const JsonValue* documentIds = json.find("documentIds");
  if (documentIds == nullptr || !documentIds->isObject()) {
    fail("invalid \"documentIds\" in the serialized index");
  }
  uint32_t slotCount = 0;
  for (const auto& [key, id] : documentIds->members()) {
    const uint32_t slot = parseShortId(key);
    if (slot >= nextId) {
      fail("short document id past \"nextId\" in the serialized index");
    }
    slotCount = std::max(slotCount, slot + 1);
  }
  ensureSlots(slotCount);
  nextId_ = nextId;
  for (const auto& [key, id] : documentIds->members()) {
    const uint32_t slot = parseShortId(key);
    slots_[slot].idJson = toJson(id);
    slots_[slot].isAlive = true;
    idToSlot_.emplace(slots_[slot].idJson, slot);
  }

  if (const JsonValue* fieldLength = json.find("fieldLength"); fieldLength != nullptr && fieldLength->isObject()) {
    for (const auto& [key, lengths] : fieldLength->members()) {
      const uint32_t slot = parseShortId(key);
      if (slot >= slotCount || !slots_[slot].isAlive || !lengths.isArray()) {
        continue;
      }
      for (size_t fieldId = 0; fieldId < lengths.items().size() && fieldId < fieldNames_.size(); ++fieldId) {
        const JsonValue& length = lengths.items()[fieldId];
        fieldLengths_[static_cast<size_t>(slot) * fieldNames_.size() + fieldId] =
            length.isNull() ? kNullFieldLength : readInteger(&length, "fieldLength", 0xFFFFFFF0);
      }
    }
  }

  if (const JsonValue* storedFields = json.find("storedFields"); storedFields != nullptr && storedFields->isObject()) {
    for (const auto& [key, fields] : storedFields->members()) {
      const uint32_t slot = parseShortId(key);
      if (slot < slotCount && slots_[slot].isAlive && fields.isObject()) {
        slots_[slot].storedJson = toJson(fields);
      }
    }
  }

  const JsonValue* index = json.find("index");
  if (index == nullptr || !index->isArray()) {
    fail("invalid \"index\" in the serialized index");
  }
  for (const auto& entry : index->items()) {
    if (!entry.isArray() || entry.items().size() != 2 || !entry.items()[0].isString() ||
        !entry.items()[1].isObject()) {
      fail("invalid term entry in the serialized index");
    }
    const std::string& term = entry.items()[0].asString();
    for (const auto& [fieldKey, frequencies] : entry.items()[1].members()) {
      const uint32_t fieldId = parseShortId(fieldKey);
      if (fieldId >= fieldNames_.size()) {
        fail("unknown field id in the serialized index");
      }
      // Version 1 nested the frequencies in a "ds" member
      const JsonValue* documents = serializationVersion == 1 ? frequencies.find("ds") : &frequencies;
      if (documents == nullptr || !documents->isObject()) {
        continue;
      }
      for (const auto& [slotKey, frequency] : documents->members()) {
        const uint32_t slot = parseShortId(slotKey);
        if (slot >= nextId) {
          fail("invalid posting in the serialized index");
        }
        const uint32_t count = readInteger(&frequency, "index");
        // Postings of discarded documents wait for a vacuum in MiniSearch: they are dropped here
        if (slot < slotCount && slots_[slot].isAlive) {
          addPosting(term, slot, count, static_cast<uint16_t>(fieldId));
        }
      }
    }
  }

  documentCount_ = readInteger(json.find("documentCount"), "documentCount");
  const JsonValue* dirtCount = json.find("dirtCount");
  dirtCount_ = dirtCount != nullptr && !dirtCount->isNull() ? readInteger(dirtCount, "dirtCount") : 0;
  if (documentCount_ != idToSlot_.size()) {
    fail("\"documentCount\" does not match \"documentIds\" in the serialized index");
  }
}

} // namespace minisearchturbo
