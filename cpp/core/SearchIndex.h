#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "IndexBuilder.h"
#include "IndexData.h"
#include "Json.h"
#include "Options.h"
#include "Search.h"

namespace minisearchturbo {

/** How the documents of a JSON file are laid out */
enum class DocumentLayout {
  /** [{ "id": ..., ... }, ...] */
  Array,
  /** { "<id>": { ... }, ... }: each key is the id of the document it maps to */
  Keyed,
};

/**
 * A MiniSearch index, safe to use from several threads. Searches read an immutable snapshot of the index
 * and never wait for a write in progress: they see the documents once the write that adds them returns.
 */
class SearchIndex {
 public:
  explicit SearchIndex(IndexOptions options);

  const IndexOptions& options() const { return options_; }

  /**
   * Adds documents. `shouldPublish` builds their searchable form now (off the JS thread); otherwise the
   * next search builds it, so adding documents one by one stays cheap.
   */
  void addAll(const JsonValue& documents, bool shouldPublish = false);
  /** Adds the documents of a JSON file. Returns the number of documents added. */
  size_t addAllFromFile(const std::string& path, DocumentLayout layout, const JsonValue& extraFields);
  void discard(std::string_view idJson);
  void removeAll();
  void vacuum();

  bool has(std::string_view idJson);
  /** The stored fields of a document, as a JSON object, or nothing when it is not in the index */
  std::optional<std::string> storedFields(std::string_view idJson);
  uint32_t documentCount();
  uint32_t dirtCount();
  size_t termCount();

  /** Runs a search; the returned data keeps the terms and ids the results refer to alive */
  std::pair<SearchResults, std::shared_ptr<const IndexData>> search(const JsonValue& query, const JsonValue& searchOptions);

  /** MiniSearch's toJSON, as JSON text */
  std::string toMiniSearchJson();
  /** Replaces the content with a MiniSearch index serialized by toJSON */
  void loadMiniSearchJson(std::string_view json);
  /** Same as loadMiniSearchJson, reading the JSON from a file */
  void loadMiniSearchJsonFile(const std::string& path);

  void saveSnapshot(const std::string& path);
  /** Replaces the content with a snapshot. Throws when it was built with other options. */
  void loadSnapshot(const std::string& path);

 private:
  IndexOptions options_;
  /** Serializes writes. Held while a write runs, never by a search on a clean index. */
  std::mutex writeMutex_;
  IndexBuilder builder_;
  /** False while the content only exists as the frozen data of a loaded snapshot */
  bool isBuilderCurrent_ = true;
  std::atomic<bool> isDirty_{false};

  std::mutex dataMutex_;
  std::shared_ptr<const IndexData> data_;

  std::shared_ptr<const IndexData> current();
  void publish(std::shared_ptr<const IndexData> data);
  /** Called with writeMutex_ held, before changing the builder */
  void ensureBuilder();
  void checkCompatible(const IndexData& data) const;
};

} // namespace minisearchturbo
