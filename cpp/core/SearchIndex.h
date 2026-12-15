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
 * A MiniSearch index, safe to use from several threads. Writes go to a builder; searches read an immutable
 * copy of it, published by the background writes when they end and by the first read after sync writes.
 *
 * - A read sees every write that returned before it. A background write first publishes the sync writes
 *   still pending, so reads during it never wait for it.
 * - has(), getStoredFields() and the counts answer from the builder after a sync write, without publishing;
 *   the first search after sync writes publishes the whole index, so batch writes before searching.
 * - A sync write on an index waits for a background write in progress on the same index.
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

  /** The data with every write that returned so far, published first if needed */
  std::shared_ptr<const IndexData> current();
  std::shared_ptr<const IndexData> published();
  void publish(std::shared_ptr<const IndexData> data);
  /** Called with writeMutex_ held: freezes the builder and publishes it, staying dirty if that fails */
  void publishBuilder();
  /**
   * Called with writeMutex_ held by a long background write before it starts: publishes the sync writes
   * still pending, so reads during the write need no lock
   */
  void publishPending();
  template <typename FromBuilder, typename FromData>
  auto read(FromBuilder&& fromBuilder, FromData&& fromData);
  /** Called with writeMutex_ held, before changing the builder */
  void ensureBuilder();
  void checkCompatible(const IndexData& data) const;
};

} // namespace minisearchturbo
