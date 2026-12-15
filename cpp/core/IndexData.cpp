#include "IndexData.h"

#include <algorithm>

namespace minisearchturbo {

namespace {

void appendFilterValues(const JsonValue& value, std::vector<std::string>& values) {
  switch (value.type()) {
    case JsonValue::Type::String:
      values.push_back(value.asString());
      break;
    case JsonValue::Type::Number:
    case JsonValue::Type::Bool:
      values.push_back(stringifyField(value));
      break;
    case JsonValue::Type::Array:
      for (const auto& item : value.items()) {
        if (!item.isArray() && !item.isObject()) {
          appendFilterValues(item, values);
        }
      }
      break;
    default:
      break;
  }
}

} // namespace

std::string_view IndexData::term(size_t index) const {
  const uint64_t start = termOffsets[index];
  return {termBlob.data + start, static_cast<size_t>(termOffsets[index + 1] - start)};
}

std::string_view IndexData::idJson(uint32_t slot) const {
  const uint64_t start = idOffsets[slot];
  return {idBlob.data + start, static_cast<size_t>(idOffsets[slot + 1] - start)};
}

std::string_view IndexData::storedJson(uint32_t slot) const {
  const uint64_t start = storedOffsets[slot];
  return {storedBlob.data + start, static_cast<size_t>(storedOffsets[slot + 1] - start)};
}

uint32_t IndexData::fieldLength(uint32_t slot, size_t fieldIdValue) const {
  return fieldLengths[static_cast<size_t>(slot) * fieldCount() + fieldIdValue];
}

int IndexData::fieldId(std::string_view name) const {
  for (size_t i = 0; i < fieldNames.size(); ++i) {
    if (fieldNames[i] == name) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

size_t IndexData::lowerBound(std::string_view text) const {
  size_t low = 0;
  size_t high = termCount();
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    if (term(middle) < text) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low;
}

std::pair<size_t, size_t> IndexData::prefixRange(std::string_view prefix) const {
  const size_t first = lowerBound(prefix);
  size_t low = first;
  size_t high = termCount();
  // First term past the range: the first one that does not start with the prefix
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    if (term(middle).substr(0, prefix.size()) == prefix) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return {first, low};
}

size_t IndexData::endOfPrefix(size_t from, std::string_view prefix) const {
  const size_t count = termCount();
  const auto startsWithPrefix = [&](size_t index) { return term(index).substr(0, prefix.size()) == prefix; };
  // Doubling steps find a term past the range, then a binary search the first one
  size_t inside = from;
  size_t step = 1;
  while (inside + step < count && startsWithPrefix(inside + step)) {
    inside += step;
    step *= 2;
  }
  size_t low = inside + 1;
  size_t high = std::min(inside + step, count);
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    if (startsWithPrefix(middle)) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low;
}

int64_t IndexData::findTerm(std::string_view text) const {
  const size_t index = lowerBound(text);
  if (index < termCount() && term(index) == text) {
    return static_cast<int64_t>(index);
  }
  return -1;
}

int64_t IndexData::slotOfId(std::string_view idJsonValue) const {
  std::lock_guard<std::mutex> lock(cacheMutex_);
  if (!idToSlot_) {
    idToSlot_ = std::make_unique<std::unordered_map<std::string_view, uint32_t>>();
    idToSlot_->reserve(documentCount);
    for (uint32_t slot = 0; slot < slotCount; ++slot) {
      if (alive[slot] != 0) {
        idToSlot_->emplace(idJson(slot), slot);
      }
    }
  }
  const auto found = idToSlot_->find(idJsonValue);
  return found == idToSlot_->end() ? -1 : static_cast<int64_t>(found->second);
}

const std::vector<std::vector<std::string>>& IndexData::filterColumn(
    const std::string& field,
    const std::string& idField) const {
  std::lock_guard<std::mutex> lock(cacheMutex_);
  if (const auto cached = filterColumns_.find(field); cached != filterColumns_.end()) {
    return *cached->second;
  }
  // Built aside and cached only once complete: a parse error leaves no half-built column behind
  auto column = std::make_unique<std::vector<std::vector<std::string>>>(slotCount);
  for (uint32_t slot = 0; slot < slotCount; ++slot) {
    if (alive[slot] == 0) {
      continue;
    }
    auto& values = (*column)[slot];
    if (field == idField) {
      const std::string_view id = idJson(slot);
      // Plain string ids, by far the most common, need no JSON parser
      if (id.size() >= 2 && id.front() == '"' && id.back() == '"' && id.find('\\') == std::string_view::npos) {
        values.emplace_back(id.substr(1, id.size() - 2));
      } else {
        appendFilterValues(parseJson(id), values);
      }
      continue;
    }
    const std::string_view stored = storedJson(slot);
    if (stored.empty()) {
      continue;
    }
    const JsonValue storedFields = parseJson(stored);
    if (const JsonValue* value = storedFields.find(field)) {
      appendFilterValues(*value, values);
    }
  }
  return *filterColumns_.emplace(field, std::move(column)).first->second;
}

} // namespace minisearchturbo
