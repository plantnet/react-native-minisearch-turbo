#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "IndexData.h"
#include "Json.h"
#include "Options.h"

namespace minisearchturbo {

/** Read access to the fields of a document, however it is laid out in the source */
class DocumentSource {
 public:
  virtual ~DocumentSource() = default;
  /** The value of a field, or nullptr when the document has no such key */
  virtual const JsonValue* field(std::string_view name) const = 0;
};

/** A JSON object document, possibly completed with extra fields */
class JsonDocument : public DocumentSource {
 public:
  explicit JsonDocument(const JsonValue& object, const JsonValue* extraFields = nullptr)
      : object_(object), extraFields_(extraFields) {}

  const JsonValue* field(std::string_view name) const override;

 private:
  const JsonValue& object_;
  const JsonValue* extraFields_;
};

/**
 * The mutable form of an index, which adds and discards documents exactly as MiniSearch does: same short
 * ids, field lengths, average field lengths and term frequencies. `freeze` gives its searchable form.
 */
class IndexBuilder {
 public:
  explicit IndexBuilder(const IndexOptions& options);
  IndexBuilder(const IndexBuilder&) = delete;
  IndexBuilder& operator=(const IndexBuilder&) = delete;
  // Moving keeps the hash map nodes, so the term pointers stay valid
  IndexBuilder(IndexBuilder&&) = default;
  IndexBuilder& operator=(IndexBuilder&&) = default;

  /** Adds a document. Throws on a missing or duplicate id. */
  void add(const DocumentSource& document);
  /** Discards a document. Throws when it is not in the index. */
  void discard(std::string_view idJson);
  bool has(std::string_view idJson) const;
  /** The stored fields JSON of a document, empty when it has none, nothing when it is not in the index */
  std::optional<std::string> storedJson(std::string_view idJson) const;
  uint32_t nextId() const { return nextId_; }
  /** Drops the postings of discarded documents */
  void vacuum();
  void clear();

  uint32_t documentCount() const { return documentCount_; }
  uint32_t dirtCount() const { return dirtCount_; }

  std::shared_ptr<const IndexData> freeze() const;

  /** Replaces the content with the one of a frozen index (to add documents to a loaded snapshot) */
  void thaw(const IndexData& data);

  /** Replaces the content with a MiniSearch index serialized by toJSON (serialization version 1 or 2) */
  void loadMiniSearchJson(const JsonValue& json);

 private:
  struct Slot {
    std::string idJson;
    std::string storedJson;
    bool isAlive = false;
  };

  struct Posting {
    uint32_t slot;
    uint32_t frequency;
    uint16_t field;
  };

  IndexOptions options_;
  std::vector<std::string> fieldNames_;
  /** Id of each options field in fieldNames_ (an index loaded from JSON may list more fields) */
  std::vector<uint16_t> optionFieldIds_;
  std::vector<Slot> slots_;
  std::vector<uint32_t> fieldLengths_;
  std::vector<double> averageFieldLength_;
  std::unordered_map<std::string, uint32_t> idToSlot_;
  std::unordered_map<std::string, uint32_t> termIds_;
  std::vector<const std::string*> terms_;
  std::vector<std::vector<Posting>> postings_;
  uint32_t nextId_ = 0;
  uint32_t documentCount_ = 0;
  uint32_t dirtCount_ = 0;

  // Reused between documents
  std::vector<std::string_view> tokens_;
  std::vector<std::string_view> uniqueTokens_;
  std::unordered_map<std::string, uint32_t> termFrequencies_;

  uint32_t newSlot(std::string idJson, std::string storedJson);
  void ensureSlots(size_t count);
  void mapOptionFields();
  uint32_t termId(const std::string& term);
  void addFieldLength(uint32_t slot, size_t fieldId, uint32_t count, uint32_t length);
  void addPosting(const std::string& term, uint32_t slot, uint32_t frequency, uint16_t field);
};

} // namespace minisearchturbo
