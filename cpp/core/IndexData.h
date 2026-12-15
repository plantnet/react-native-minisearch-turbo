#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Options.h"

namespace minisearchturbo {

template <typename T>
struct Span {
  const T* data = nullptr;
  size_t size = 0;

  const T& operator[](size_t index) const { return data[index]; }
  const T* begin() const { return data; }
  const T* end() const { return data + size; }
};

inline constexpr uint32_t kAbsentFieldLength = 0xFFFFFFFF;
/**
 * A null field length read from a MiniSearch JSON index (a hole of a JavaScript array). Like an absent field it
 * has no postings, but MiniSearch's discard counts it as a length of 0 in the average field length.
 */
inline constexpr uint32_t kNullFieldLength = 0xFFFFFFFE;

inline bool hasFieldLength(uint32_t length) {
  return length != kAbsentFieldLength && length != kNullFieldLength;
}

/**
 * The immutable, searchable form of an index. Its arrays live either in vectors built in memory or in a
 * memory-mapped snapshot file, read in place. Every document slot keeps its MiniSearch short id: slot `n`
 * is short id `n`. A discarded slot keeps its short id, never reused as in MiniSearch, but no data.
 *
 * Terms are sorted by their UTF-8 bytes, so a prefix is a contiguous range. The postings of a term are
 * sorted by field, then by slot, and never point to a discarded slot.
 */
struct IndexData {
  std::vector<std::string> fieldNames;
  std::vector<std::string> storeFields;
  TermProcessor processTerm = TermProcessor::Lowercase;

  std::string idField;
  uint32_t slotCount = 0;
  /** MiniSearch's nextId: the short id of the next document added, at least slotCount */
  uint32_t nextId = 0;
  uint32_t documentCount = 0;
  uint32_t dirtCount = 0;

  Span<double> averageFieldLength;
  /** 1 for a document in the index, 0 for a discarded one */
  Span<uint8_t> alive;
  /** JSON of each document id (`idOffsets` has slotCount + 1 entries) */
  Span<uint64_t> idOffsets;
  Span<char> idBlob;
  /** JSON object of the stored fields of each document, empty when none */
  Span<uint64_t> storedOffsets;
  Span<char> storedBlob;
  /** slotCount × fieldCount unique token counts, kAbsentFieldLength / kNullFieldLength when the field was missing */
  Span<uint32_t> fieldLengths;

  Span<uint64_t> termOffsets;
  Span<char> termBlob;
  Span<uint64_t> postingOffsets;
  Span<uint32_t> postingSlots;
  Span<uint32_t> postingFrequencies;
  Span<uint16_t> postingFields;

  /** Keeps the memory the spans point to alive */
  std::shared_ptr<const void> storage;

  size_t fieldCount() const { return fieldNames.size(); }
  size_t termCount() const { return termOffsets.size == 0 ? 0 : termOffsets.size - 1; }
  std::string_view term(size_t index) const;
  std::string_view idJson(uint32_t slot) const;
  std::string_view storedJson(uint32_t slot) const;
  uint32_t fieldLength(uint32_t slot, size_t fieldId) const;
  int fieldId(std::string_view name) const;

  /** Index of the first term not less than `text` */
  size_t lowerBound(std::string_view text) const;
  /** The terms starting with `prefix`, as [first, last) */
  std::pair<size_t, size_t> prefixRange(std::string_view prefix) const;
  /**
   * The first term after `from` that does not start with `prefix`, the term at `from` starting with it.
   * Galloping from `from`: cheap when the range is short, as when a search skips a branch of the terms
   */
  size_t endOfPrefix(size_t from, std::string_view prefix) const;
  /** Index of `text` in the terms, or -1 */
  int64_t findTerm(std::string_view text) const;

  /** Slot of the document with this id JSON, or -1. Built on first use. */
  int64_t slotOfId(std::string_view idJson) const;

  /** The string values of a stored field (or of the id) per slot, for filters. Built on first use. */
  const std::vector<std::vector<std::string>>& filterColumn(const std::string& field, const std::string& idField) const;

 private:
  mutable std::mutex cacheMutex_;
  mutable std::unique_ptr<std::unordered_map<std::string_view, uint32_t>> idToSlot_;
  mutable std::unordered_map<std::string, std::unique_ptr<std::vector<std::vector<std::string>>>> filterColumns_;
};

} // namespace minisearchturbo
