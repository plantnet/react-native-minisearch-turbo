#pragma once

#include <MinisearchTurboSpecJSI.h>

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

// The engine headers are included by the .cpp only: CocoaPods flattens the headers of a pod built as a
// framework, so a "core/..." path would not resolve from here
namespace minisearchturbo {
class SearchIndex;
class Worker;
} // namespace minisearchturbo

namespace facebook::react {

/**
 * The C++ Turbo Module. Sync methods run on the JS thread, async ones on one serial background thread
 * per module, so the operations on an index run in the order they were called. A search reads the last
 * published copy of the index (see SearchIndex for when a read waits for a write).
 */
class MinisearchTurboImpl : public NativeMinisearchTurboCxxSpec<MinisearchTurboImpl> {
 public:
  explicit MinisearchTurboImpl(std::shared_ptr<CallInvoker> jsInvoker);
  ~MinisearchTurboImpl() override;

  double createIndex(jsi::Runtime& rt, std::string optionsJson);
  void releaseIndex(jsi::Runtime& rt, double handle);

  void addAll(jsi::Runtime& rt, double handle, std::string documentsJson);
  jsi::Value addAllAsync(jsi::Runtime& rt, double handle, std::string documentsJson);
  jsi::Value addAllFromFile(
      jsi::Runtime& rt,
      double handle,
      std::string path,
      std::string layout,
      std::string extraFieldsJson);
  void discard(jsi::Runtime& rt, double handle, std::string idJson);
  void removeAll(jsi::Runtime& rt, double handle);
  jsi::Value vacuum(jsi::Runtime& rt, double handle);

  bool has(jsi::Runtime& rt, double handle, std::string idJson);
  std::optional<jsi::String> getStoredFields(jsi::Runtime& rt, double handle, std::string idJson);
  jsi::Object getCounts(jsi::Runtime& rt, double handle);
  double getTermCount(jsi::Runtime& rt, double handle);

  jsi::Object search(jsi::Runtime& rt, double handle, std::string queryJson, std::string optionsJson);
  jsi::Value searchAsync(jsi::Runtime& rt, double handle, std::string queryJson, std::string optionsJson);

  jsi::String toJSON(jsi::Runtime& rt, double handle);
  void loadJSON(jsi::Runtime& rt, double handle, std::string json);
  jsi::Value loadJSONAsync(jsi::Runtime& rt, double handle, std::string json);
  jsi::Value loadJSONFile(jsi::Runtime& rt, double handle, std::string path);
  jsi::Value saveSnapshot(jsi::Runtime& rt, double handle, std::string path);
  jsi::Value loadSnapshot(jsi::Runtime& rt, double handle, std::string path);

 private:
  std::mutex indexesMutex_;
  std::unordered_map<int, std::shared_ptr<minisearchturbo::SearchIndex>> indexes_;
  int nextHandle_ = 1;
  std::shared_ptr<minisearchturbo::Worker> worker_;

  std::shared_ptr<minisearchturbo::SearchIndex> index(jsi::Runtime& rt, double handle);
};

} // namespace facebook::react
