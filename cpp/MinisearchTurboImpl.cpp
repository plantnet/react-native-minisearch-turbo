#include "MinisearchTurboImpl.h"

#include <exception>
#include <functional>
#include <utility>
#include <vector>

#include "core/Json.h"
#include "core/SearchIndex.h"
#include "core/Worker.h"

namespace facebook::react {

using minisearchturbo::DocumentLayout;
using minisearchturbo::IndexData;
using minisearchturbo::IndexOptions;
using minisearchturbo::JsonValue;
using minisearchturbo::SearchIndex;
using minisearchturbo::SearchResults;

namespace {

/** Settles a JavaScript promise from any thread; the value is built on the JS thread */
class Settler {
 public:
  void attach(AsyncCallback<> resolve, AsyncCallback<> reject) {
    std::lock_guard<std::mutex> lock(mutex_);
    resolve_ = std::move(resolve);
    reject_ = std::move(reject);
  }

  void resolve(std::function<jsi::Value(jsi::Runtime&)> makeValue) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!resolve_) {
      return;
    }
    resolve_->call([makeValue = std::move(makeValue), reject = *reject_](jsi::Runtime& rt, jsi::Function& resolve) {
      try {
        resolve.call(rt, makeValue(rt));
      } catch (const std::exception& error) {
        const std::string message = error.what();
        reject.call([message](jsi::Runtime& runtime, jsi::Function& rejectFunction) {
          rejectFunction.call(runtime, jsi::JSError(runtime, message).value());
        });
      }
    });
    resolve_.reset();
    reject_.reset();
  }

  void reject(std::string message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!reject_) {
      return;
    }
    reject_->call([message = std::move(message)](jsi::Runtime& rt, jsi::Function& reject) {
      reject.call(rt, jsi::JSError(rt, message).value());
    });
    resolve_.reset();
    reject_.reset();
  }

 private:
  std::mutex mutex_;
  std::optional<AsyncCallback<>> resolve_;
  std::optional<AsyncCallback<>> reject_;
};

/**
 * Runs `work` on the worker and settles the returned promise with what `work` gives back: a function
 * building the resolved value on the JS thread.
 */
jsi::Value runAsync(
    jsi::Runtime& rt,
    const std::shared_ptr<CallInvoker>& jsInvoker,
    minisearchturbo::Worker& worker,
    std::function<std::function<jsi::Value(jsi::Runtime&)>()> work) {
  auto settler = std::make_shared<Settler>();
  auto executor = jsi::Function::createFromHostFunction(
      rt,
      jsi::PropNameID::forAscii(rt, "executor"),
      2,
      [settler, jsInvoker](jsi::Runtime& runtime, const jsi::Value&, const jsi::Value* args, size_t count) {
        if (count < 2) {
          throw jsi::JSError(runtime, "Promise executor called without resolve and reject");
        }
        settler->attach(
            AsyncCallback<>(runtime, args[0].asObject(runtime).asFunction(runtime), jsInvoker),
            AsyncCallback<>(runtime, args[1].asObject(runtime).asFunction(runtime), jsInvoker));
        return jsi::Value::undefined();
      });
  jsi::Value promise = rt.global().getPropertyAsFunction(rt, "Promise").callAsConstructor(rt, executor);

  worker.post([settler, work = std::move(work)] {
    try {
      settler->resolve(work());
    } catch (const std::exception& error) {
      settler->reject(error.what());
    } catch (...) {
      settler->reject("MiniSearch: unknown native error");
    }
  });
  return promise;
}

std::function<jsi::Value(jsi::Runtime&)> resolveUndefined() {
  return [](jsi::Runtime&) { return jsi::Value::undefined(); };
}

jsi::Value jsonToJs(jsi::Runtime& rt, std::string_view json) {
  // Plain string ids are by far the most common: skip the JSON parser for them
  if (json.size() >= 2 && json.front() == '"' && json.back() == '"' &&
      json.find('\\') == std::string_view::npos) {
    return jsi::String::createFromUtf8(
        rt, reinterpret_cast<const uint8_t*>(json.data() + 1), json.size() - 2);
  }
  return jsi::Value::createFromJsonUtf8(rt, reinterpret_cast<const uint8_t*>(json.data()), json.size());
}

jsi::Object resultsToJs(jsi::Runtime& rt, const SearchResults& results, const IndexData& data) {
  const jsi::PropNameID idName = jsi::PropNameID::forAscii(rt, "id");
  const jsi::PropNameID scoreName = jsi::PropNameID::forAscii(rt, "score");
  const jsi::PropNameID termsName = jsi::PropNameID::forAscii(rt, "terms");
  const jsi::PropNameID queryTermsName = jsi::PropNameID::forAscii(rt, "queryTerms");
  const jsi::PropNameID matchName = jsi::PropNameID::forAscii(rt, "match");

  std::vector<jsi::String> queryTerms;
  queryTerms.reserve(results.queryTerms.size());
  for (const auto& term : results.queryTerms) {
    queryTerms.push_back(jsi::String::createFromUtf8(rt, term));
  }

  jsi::Array hits(rt, results.hits.size());
  for (size_t i = 0; i < results.hits.size(); ++i) {
    const auto& hit = results.hits[i];
    jsi::Object result(rt);
    result.setProperty(rt, idName, jsonToJs(rt, data.idJson(hit.slot)));
    result.setProperty(rt, scoreName, hit.score);

    jsi::Array terms(rt, hit.match.size());
    jsi::Object match(rt);
    for (size_t m = 0; m < hit.match.size(); ++m) {
      const auto& [termIndex, fieldIds] = hit.match[m];
      const std::string_view term = data.term(termIndex);
      jsi::String termValue =
          jsi::String::createFromUtf8(rt, reinterpret_cast<const uint8_t*>(term.data()), term.size());
      jsi::Array fields(rt, fieldIds.size());
      for (size_t f = 0; f < fieldIds.size(); ++f) {
        fields.setValueAtIndex(rt, f, jsi::String::createFromUtf8(rt, data.fieldNames[fieldIds[f]]));
      }
      match.setProperty(rt, jsi::PropNameID::forString(rt, termValue), fields);
      terms.setValueAtIndex(rt, m, std::move(termValue));
    }
    result.setProperty(rt, termsName, terms);

    jsi::Array hitQueryTerms(rt, hit.queryTerms.size());
    for (size_t t = 0; t < hit.queryTerms.size(); ++t) {
      hitQueryTerms.setValueAtIndex(rt, t, jsi::Value(rt, queryTerms[hit.queryTerms[t]]));
    }
    result.setProperty(rt, queryTermsName, hitQueryTerms);
    result.setProperty(rt, matchName, match);

    // Object.assign(result, storedFields), as MiniSearch does
    const std::string_view stored = data.storedJson(hit.slot);
    if (!stored.empty()) {
      jsi::Object fields = jsonToJs(rt, stored).asObject(rt);
      jsi::Array names = fields.getPropertyNames(rt);
      for (size_t n = 0; n < names.size(rt); ++n) {
        jsi::PropNameID name = jsi::PropNameID::forString(rt, names.getValueAtIndex(rt, n).asString(rt));
        result.setProperty(rt, name, fields.getProperty(rt, name));
      }
    }
    hits.setValueAtIndex(rt, i, std::move(result));
  }

  jsi::Object output(rt);
  output.setProperty(rt, "results", hits);
  output.setProperty(rt, "total", static_cast<double>(results.total));
  return output;
}

JsonValue parseOrEmpty(const std::string& json) {
  return json.empty() ? JsonValue() : minisearchturbo::parseJson(json);
}

template <typename Fn>
auto rethrowAsJsError(jsi::Runtime& rt, Fn&& fn) -> decltype(fn()) {
  try {
    return fn();
  } catch (const jsi::JSIException&) {
    throw;
  } catch (const std::exception& error) {
    throw jsi::JSError(rt, error.what());
  }
}

} // namespace

MinisearchTurboImpl::MinisearchTurboImpl(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeMinisearchTurboCxxSpec(std::move(jsInvoker)), worker_(std::make_shared<minisearchturbo::Worker>()) {}

MinisearchTurboImpl::~MinisearchTurboImpl() {
  worker_->stop();
}

std::shared_ptr<SearchIndex> MinisearchTurboImpl::index(jsi::Runtime& rt, double handle) {
  std::lock_guard<std::mutex> lock(indexesMutex_);
  const auto found = indexes_.find(static_cast<int>(handle));
  if (found == indexes_.end()) {
    throw jsi::JSError(rt, "MiniSearch: this index was released");
  }
  return found->second;
}

double MinisearchTurboImpl::createIndex(jsi::Runtime& rt, std::string optionsJson) {
  auto created = rethrowAsJsError(rt, [&] {
    return std::make_shared<SearchIndex>(IndexOptions::fromJson(minisearchturbo::parseJson(optionsJson)));
  });
  std::lock_guard<std::mutex> lock(indexesMutex_);
  const int handle = nextHandle_++;
  indexes_.emplace(handle, std::move(created));
  return handle;
}

void MinisearchTurboImpl::releaseIndex(jsi::Runtime&, double handle) {
  // Tasks already posted keep the index alive until they finish
  std::lock_guard<std::mutex> lock(indexesMutex_);
  indexes_.erase(static_cast<int>(handle));
}

void MinisearchTurboImpl::addAll(jsi::Runtime& rt, double handle, std::string documentsJson) {
  auto target = index(rt, handle);
  rethrowAsJsError(rt, [&] { target->addAll(minisearchturbo::parseJson(documentsJson)); });
}

jsi::Value MinisearchTurboImpl::addAllAsync(jsi::Runtime& rt, double handle, std::string documentsJson) {
  auto target = index(rt, handle);
  return runAsync(rt, jsInvoker_, *worker_, [target, documentsJson = std::move(documentsJson)] {
    target->addAll(minisearchturbo::parseJson(documentsJson), true);
    return resolveUndefined();
  });
}

jsi::Value MinisearchTurboImpl::addAllFromFile(
    jsi::Runtime& rt,
    double handle,
    std::string path,
    std::string layout,
    std::string extraFieldsJson) {
  auto target = index(rt, handle);
  if (layout != "array" && layout != "keyed") {
    throw jsi::JSError(rt, "MiniSearch: layout must be \"array\" or \"keyed\"");
  }
  return runAsync(
      rt,
      jsInvoker_,
      *worker_,
      [target, path = std::move(path), layout = std::move(layout), extraFieldsJson = std::move(extraFieldsJson)] {
        const size_t added = target->addAllFromFile(
            path, layout == "keyed" ? DocumentLayout::Keyed : DocumentLayout::Array, parseOrEmpty(extraFieldsJson));
        return std::function<jsi::Value(jsi::Runtime&)>(
            [added](jsi::Runtime&) { return jsi::Value(static_cast<double>(added)); });
      });
}

void MinisearchTurboImpl::discard(jsi::Runtime& rt, double handle, std::string idJson) {
  auto target = index(rt, handle);
  rethrowAsJsError(rt, [&] { target->discard(idJson); });
}

void MinisearchTurboImpl::removeAll(jsi::Runtime& rt, double handle) {
  index(rt, handle)->removeAll();
}

jsi::Value MinisearchTurboImpl::vacuum(jsi::Runtime& rt, double handle) {
  auto target = index(rt, handle);
  return runAsync(rt, jsInvoker_, *worker_, [target] {
    target->vacuum();
    return resolveUndefined();
  });
}

bool MinisearchTurboImpl::has(jsi::Runtime& rt, double handle, std::string idJson) {
  return index(rt, handle)->has(idJson);
}

std::optional<jsi::String> MinisearchTurboImpl::getStoredFields(jsi::Runtime& rt, double handle, std::string idJson) {
  auto stored = index(rt, handle)->storedFields(idJson);
  if (!stored) {
    return std::nullopt;
  }
  return jsi::String::createFromUtf8(rt, *stored);
}

jsi::Object MinisearchTurboImpl::getCounts(jsi::Runtime& rt, double handle) {
  auto target = index(rt, handle);
  jsi::Object counts(rt);
  counts.setProperty(rt, "documentCount", static_cast<double>(target->documentCount()));
  counts.setProperty(rt, "dirtCount", static_cast<double>(target->dirtCount()));
  return counts;
}

double MinisearchTurboImpl::getTermCount(jsi::Runtime& rt, double handle) {
  auto target = index(rt, handle);
  return rethrowAsJsError(rt, [&] { return static_cast<double>(target->termCount()); });
}

jsi::Object MinisearchTurboImpl::search(
    jsi::Runtime& rt,
    double handle,
    std::string queryJson,
    std::string optionsJson) {
  auto target = index(rt, handle);
  return rethrowAsJsError(rt, [&] {
    auto [results, data] = target->search(minisearchturbo::parseJson(queryJson), parseOrEmpty(optionsJson));
    return resultsToJs(rt, results, *data);
  });
}

jsi::Value MinisearchTurboImpl::searchAsync(
    jsi::Runtime& rt,
    double handle,
    std::string queryJson,
    std::string optionsJson) {
  auto target = index(rt, handle);
  return runAsync(
      rt, jsInvoker_, *worker_, [target, queryJson = std::move(queryJson), optionsJson = std::move(optionsJson)] {
        auto [results, data] = target->search(minisearchturbo::parseJson(queryJson), parseOrEmpty(optionsJson));
        auto shared = std::make_shared<SearchResults>(std::move(results));
        return std::function<jsi::Value(jsi::Runtime&)>([shared, data = std::move(data)](jsi::Runtime& runtime) {
          return jsi::Value(runtime, resultsToJs(runtime, *shared, *data));
        });
      });
}

jsi::String MinisearchTurboImpl::toJSON(jsi::Runtime& rt, double handle) {
  auto target = index(rt, handle);
  return jsi::String::createFromUtf8(rt, rethrowAsJsError(rt, [&] { return target->toMiniSearchJson(); }));
}

void MinisearchTurboImpl::loadJSON(jsi::Runtime& rt, double handle, std::string json) {
  auto target = index(rt, handle);
  rethrowAsJsError(rt, [&] { target->loadMiniSearchJson(json); });
}

jsi::Value MinisearchTurboImpl::loadJSONAsync(jsi::Runtime& rt, double handle, std::string json) {
  auto target = index(rt, handle);
  return runAsync(rt, jsInvoker_, *worker_, [target, json = std::move(json)] {
    target->loadMiniSearchJson(json);
    return resolveUndefined();
  });
}

jsi::Value MinisearchTurboImpl::loadJSONFile(jsi::Runtime& rt, double handle, std::string path) {
  auto target = index(rt, handle);
  return runAsync(rt, jsInvoker_, *worker_, [target, path = std::move(path)] {
    target->loadMiniSearchJsonFile(path);
    return resolveUndefined();
  });
}

jsi::Value MinisearchTurboImpl::saveSnapshot(jsi::Runtime& rt, double handle, std::string path) {
  auto target = index(rt, handle);
  return runAsync(rt, jsInvoker_, *worker_, [target, path = std::move(path)] {
    target->saveSnapshot(path);
    return resolveUndefined();
  });
}

jsi::Value MinisearchTurboImpl::loadSnapshot(jsi::Runtime& rt, double handle, std::string path) {
  auto target = index(rt, handle);
  return runAsync(rt, jsInvoker_, *worker_, [target, path = std::move(path)] {
    target->loadSnapshot(path);
    return resolveUndefined();
  });
}

} // namespace facebook::react
