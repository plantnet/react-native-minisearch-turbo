#include "SearchIndex.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>

#include "Snapshot.h"

namespace minisearchturbo {

namespace {

/** A document of a keyed file: its id is the key, its fields the members of the value */
class KeyedDocument : public DocumentSource {
 public:
  KeyedDocument(const std::string& idField, const JsonValue& id, const JsonValue& value, const JsonValue* extraFields)
      : idField_(idField), id_(id), value_(value), extraFields_(extraFields) {}

  const JsonValue* field(std::string_view name) const override {
    if (name == idField_) {
      return &id_;
    }
    if (extraFields_ != nullptr) {
      if (const JsonValue* extra = extraFields_->find(name)) {
        return extra;
      }
    }
    return value_.isObject() ? value_.find(name) : nullptr;
  }

 private:
  const std::string& idField_;
  const JsonValue& id_;
  const JsonValue& value_;
  const JsonValue* extraFields_;
};

/** A read-only memory map of a whole file */
class MappedText {
 public:
  explicit MappedText(const std::string& path) {
    const int descriptor = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (descriptor < 0) {
      throw std::runtime_error("MiniSearch: cannot open " + path + ": " + std::strerror(errno));
    }
    struct stat status {};
    if (fstat(descriptor, &status) != 0) {
      close(descriptor);
      throw std::runtime_error("MiniSearch: cannot read " + path + ": " + std::strerror(errno));
    }
    length_ = static_cast<size_t>(status.st_size);
    if (length_ > 0) {
      address_ = mmap(nullptr, length_, PROT_READ, MAP_PRIVATE, descriptor, 0);
    }
    close(descriptor);
    if (address_ == MAP_FAILED) {
      address_ = nullptr;
      throw std::runtime_error("MiniSearch: cannot map " + path + ": " + std::strerror(errno));
    }
  }
  ~MappedText() {
    if (address_ != nullptr) {
      munmap(address_, length_);
    }
  }
  MappedText(const MappedText&) = delete;
  MappedText& operator=(const MappedText&) = delete;

  std::string_view text() const { return {static_cast<const char*>(address_), address_ == nullptr ? 0 : length_}; }

 private:
  void* address_ = nullptr;
  size_t length_ = 0;
};

void appendShortIdKey(uint32_t slot, std::string& output) {
  output.push_back('"');
  output.append(std::to_string(slot));
  output.append("\":");
}

} // namespace

SearchIndex::SearchIndex(IndexOptions options)
    : options_(std::move(options)), builder_(options_), data_(builder_.freeze()) {}

std::shared_ptr<const IndexData> SearchIndex::current() {
  if (isDirty_.load()) {
    // A sync write is not published yet: publish it, waiting for a write in progress if needed, so a read
    // always sees the writes that returned before it
    std::lock_guard<std::mutex> writeLock(writeMutex_);
    if (isDirty_.load()) {
      publishBuilder();
    }
  }
  return published();
}

std::shared_ptr<const IndexData> SearchIndex::published() {
  std::lock_guard<std::mutex> lock(dataMutex_);
  return data_;
}

void SearchIndex::publish(std::shared_ptr<const IndexData> data) {
  {
    std::lock_guard<std::mutex> lock(dataMutex_);
    data_ = std::move(data);
  }
  isDirty_.store(false);
}

void SearchIndex::publishPending() {
  if (isDirty_.load()) {
    publishBuilder();
  }
}

void SearchIndex::publishBuilder() {
  try {
    publish(builder_.freeze());
  } catch (...) {
    // The builder holds the change: the next read publishes it again rather than serve older data
    isDirty_.store(true);
    throw;
  }
}

void SearchIndex::ensureBuilder() {
  if (isBuilderCurrent_) {
    return;
  }
  std::shared_ptr<const IndexData> data;
  {
    std::lock_guard<std::mutex> lock(dataMutex_);
    data = data_;
  }
  builder_.thaw(*data);
  isBuilderCurrent_ = true;
}

void SearchIndex::addAll(const JsonValue& documents, bool shouldPublish) {
  if (!documents.isArray()) {
    throw std::invalid_argument("MiniSearch: addAll expects an array of documents");
  }
  std::lock_guard<std::mutex> writeLock(writeMutex_);
  if (shouldPublish) {
    publishPending();
  }
  ensureBuilder();
  // Like MiniSearch, the documents before a failing one stay added
  try {
    for (const auto& document : documents.items()) {
      if (!document.isObject()) {
        throw std::invalid_argument("MiniSearch: a document must be an object");
      }
      builder_.add(JsonDocument(document));
    }
  } catch (...) {
    isDirty_.store(true);
    throw;
  }
  if (shouldPublish) {
    publishBuilder();
  } else {
    isDirty_.store(true);
  }
}

size_t SearchIndex::addAllFromFile(const std::string& path, DocumentLayout layout, const JsonValue& extraFields) {
  const MappedText file(path);
  const JsonValue* extra = extraFields.isObject() ? &extraFields : nullptr;

  std::lock_guard<std::mutex> writeLock(writeMutex_);
  publishPending();
  ensureBuilder();
  size_t added = 0;
  try {
    forEachTopLevelElement(file.text(), [&](std::string_view key, const JsonValue& value) {
      if (layout == DocumentLayout::Keyed) {
        const JsonValue id = JsonValue::makeString(std::string(key));
        builder_.add(KeyedDocument(options_.idField, id, value, extra));
      } else {
        if (!value.isObject()) {
          throw std::invalid_argument("MiniSearch: a document must be an object");
        }
        builder_.add(JsonDocument(value, extra));
      }
      ++added;
    });
  } catch (...) {
    isDirty_.store(true);
    throw;
  }
  publishBuilder();
  return added;
}

void SearchIndex::discard(std::string_view idJson) {
  std::lock_guard<std::mutex> writeLock(writeMutex_);
  ensureBuilder();
  builder_.discard(idJson);
  isDirty_.store(true);
}

void SearchIndex::removeAll() {
  std::lock_guard<std::mutex> writeLock(writeMutex_);
  builder_.clear();
  isBuilderCurrent_ = true;
  publishBuilder();
}

void SearchIndex::vacuum() {
  std::lock_guard<std::mutex> writeLock(writeMutex_);
  publishPending();
  ensureBuilder();
  builder_.vacuum();
  publishBuilder();
}

template <typename FromBuilder, typename FromData>
auto SearchIndex::read(FromBuilder&& fromBuilder, FromData&& fromData) {
  if (isDirty_.load()) {
    // Unpublished sync writes: the builder answers, without freezing the whole index for one lookup
    std::lock_guard<std::mutex> writeLock(writeMutex_);
    if (isDirty_.load()) {
      return fromBuilder(builder_);
    }
  }
  return fromData(*published());
}

bool SearchIndex::has(std::string_view idJson) {
  return read(
      [idJson](const IndexBuilder& builder) { return builder.has(idJson); },
      [idJson](const IndexData& data) { return data.slotOfId(idJson) >= 0; });
}

std::optional<std::string> SearchIndex::storedFields(std::string_view idJson) {
  auto stored = read(
      [idJson](const IndexBuilder& builder) { return builder.storedJson(idJson); },
      [idJson](const IndexData& data) -> std::optional<std::string> {
        const int64_t slot = data.slotOfId(idJson);
        if (slot < 0) {
          return std::nullopt;
        }
        return std::string(data.storedJson(static_cast<uint32_t>(slot)));
      });
  // MiniSearch has no stored fields entry when storeFields is empty
  if (stored && stored->empty()) {
    return options_.storeFields.empty() ? std::nullopt : std::optional<std::string>("{}");
  }
  return stored;
}

uint32_t SearchIndex::documentCount() {
  return read(
      [](const IndexBuilder& builder) { return builder.documentCount(); },
      [](const IndexData& data) { return data.documentCount; });
}

uint32_t SearchIndex::dirtCount() {
  return read(
      [](const IndexBuilder& builder) { return builder.dirtCount(); },
      [](const IndexData& data) { return data.dirtCount; });
}

size_t SearchIndex::termCount() {
  return current()->termCount();
}

std::pair<SearchResults, std::shared_ptr<const IndexData>> SearchIndex::search(
    const JsonValue& query,
    const JsonValue& searchOptions) {
  auto data = current();
  return {minisearchturbo::search(*data, options_, query, searchOptions), data};
}

std::string SearchIndex::toMiniSearchJson() {
  const auto data = current();
  const IndexData& index = *data;
  std::string json;
  json.reserve(index.termBlob.size * 4 + index.idBlob.size * 2 + index.storedBlob.size + 1024);

  json.append("{\"documentCount\":");
  json.append(std::to_string(index.documentCount));
  json.append(",\"nextId\":");
  json.append(std::to_string(index.nextId));

  json.append(",\"documentIds\":{");
  bool isFirst = true;
  for (uint32_t slot = 0; slot < index.slotCount; ++slot) {
    if (index.alive[slot] == 0) {
      continue;
    }
    if (!isFirst) {
      json.push_back(',');
    }
    isFirst = false;
    appendShortIdKey(slot, json);
    json.append(index.idJson(slot));
  }

  json.append("},\"fieldIds\":{");
  for (size_t fieldId = 0; fieldId < index.fieldCount(); ++fieldId) {
    if (fieldId > 0) {
      json.push_back(',');
    }
    writeJsonString(index.fieldNames[fieldId], json);
    json.push_back(':');
    json.append(std::to_string(fieldId));
  }

  json.append("},\"fieldLength\":{");
  isFirst = true;
  for (uint32_t slot = 0; slot < index.slotCount; ++slot) {
    if (index.alive[slot] == 0) {
      continue;
    }
    if (!isFirst) {
      json.push_back(',');
    }
    isFirst = false;
    appendShortIdKey(slot, json);
    // A sparse array in JavaScript: fields after the last present one are not listed
    size_t length = index.fieldCount();
    while (length > 0 && index.fieldLength(slot, length - 1) == kAbsentFieldLength) {
      --length;
    }
    json.push_back('[');
    for (size_t fieldId = 0; fieldId < length; ++fieldId) {
      if (fieldId > 0) {
        json.push_back(',');
      }
      const uint32_t fieldLength = index.fieldLength(slot, fieldId);
      json.append(hasFieldLength(fieldLength) ? std::to_string(fieldLength) : "null");
    }
    json.push_back(']');
  }

  json.append("},\"averageFieldLength\":[");
  for (size_t fieldId = 0; fieldId < index.fieldCount(); ++fieldId) {
    if (fieldId > 0) {
      json.push_back(',');
    }
    json.append(formatJsNumber(index.averageFieldLength[fieldId]));
  }

  json.append("],\"storedFields\":{");
  isFirst = true;
  if (!options_.storeFields.empty()) {
    for (uint32_t slot = 0; slot < index.slotCount; ++slot) {
      if (index.alive[slot] == 0) {
        continue;
      }
      if (!isFirst) {
        json.push_back(',');
      }
      isFirst = false;
      appendShortIdKey(slot, json);
      const std::string_view stored = index.storedJson(slot);
      json.append(stored.empty() ? std::string_view("{}") : stored);
    }
  }

  json.append("},\"dirtCount\":");
  json.append(std::to_string(index.dirtCount));

  json.append(",\"index\":[");
  for (size_t termIndex = 0; termIndex < index.termCount(); ++termIndex) {
    if (termIndex > 0) {
      json.push_back(',');
    }
    json.push_back('[');
    writeJsonString(index.term(termIndex), json);
    json.append(",{");
    int currentField = -1;
    for (uint64_t at = index.postingOffsets[termIndex]; at < index.postingOffsets[termIndex + 1]; ++at) {
      const int field = index.postingFields[at];
      if (field != currentField) {
        if (currentField >= 0) {
          json.append("},");
        }
        currentField = field;
        json.push_back('"');
        json.append(std::to_string(field));
        json.append("\":{");
      } else {
        json.push_back(',');
      }
      appendShortIdKey(index.postingSlots[at], json);
      json.append(std::to_string(index.postingFrequencies[at]));
    }
    if (currentField >= 0) {
      json.push_back('}');
    }
    json.append("}]");
  }
  json.append("],\"serializationVersion\":2}");
  return json;
}

void SearchIndex::loadMiniSearchJson(std::string_view json) {
  const JsonValue parsed = parseJson(json);
  std::lock_guard<std::mutex> writeLock(writeMutex_);
  IndexBuilder loaded(options_);
  loaded.loadMiniSearchJson(parsed);
  builder_ = std::move(loaded);
  isBuilderCurrent_ = true;
  publish(builder_.freeze());
}

void SearchIndex::loadMiniSearchJsonFile(const std::string& path) {
  const MappedText file(path);
  loadMiniSearchJson(file.text());
}

void SearchIndex::checkCompatible(const IndexData& data) const {
  if (data.processTerm != options_.processTerm || data.storeFields != options_.storeFields ||
      data.idField != options_.idField) {
    throw std::invalid_argument(
        "MiniSearch: the snapshot was built with other options (idField, storeFields or processTerm)");
  }
  // An index loaded from a MiniSearch JSON may list more fields than the options
  for (const auto& field : options_.fields) {
    if (data.fieldId(field) < 0) {
      throw std::invalid_argument("MiniSearch: the snapshot was built with other fields");
    }
  }
}

void SearchIndex::saveSnapshot(const std::string& path) {
  writeSnapshot(*current(), path);
}

void SearchIndex::loadSnapshot(const std::string& path) {
  auto data = readSnapshot(path);
  checkCompatible(*data);
  std::lock_guard<std::mutex> writeLock(writeMutex_);
  builder_.clear();
  isBuilderCurrent_ = false;
  publish(std::move(data));
}

} // namespace minisearchturbo
