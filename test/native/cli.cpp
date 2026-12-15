// Host test driver of the C++ engine. Reads a scenario, prints what each step returns as JSON lines.
//   { "options": {...}, "steps": [ { "op": "addAll", "documents": [...] }, { "op": "search", "query": ..., "options": {...} }, ... ] }
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>

#include "Json.h"
#include "SearchIndex.h"

using namespace minisearchturbo;

namespace {

std::string readFile(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  std::stringstream buffer;
  buffer << file.rdbuf();
  return buffer.str();
}

std::string resultsJson(SearchIndex& index, const JsonValue& query, const JsonValue& options) {
  auto [results, data] = index.search(query, options);
  std::string json = "[";
  for (size_t i = 0; i < results.hits.size(); ++i) {
    const SearchHit& hit = results.hits[i];
    if (i > 0) json.push_back(',');
    json.append("{\"id\":");
    json.append(data->idJson(hit.slot));
    json.append(",\"score\":");
    json.append(formatJsNumber(hit.score));
    // The matched terms in the order of hit.match, as the Turbo Module fills result.terms
    json.append(",\"terms\":[");
    for (size_t m = 0; m < hit.match.size(); ++m) {
      if (m > 0) json.push_back(',');
      writeJsonString(data->term(hit.match[m].first), json);
    }
    json.append("],\"queryTerms\":[");
    for (size_t t = 0; t < hit.queryTerms.size(); ++t) {
      if (t > 0) json.push_back(',');
      writeJsonString(results.queryTerms[hit.queryTerms[t]], json);
    }
    json.append("],\"match\":{");
    for (size_t m = 0; m < hit.match.size(); ++m) {
      if (m > 0) json.push_back(',');
      writeJsonString(data->term(hit.match[m].first), json);
      json.append(":[");
      for (size_t f = 0; f < hit.match[m].second.size(); ++f) {
        if (f > 0) json.push_back(',');
        writeJsonString(data->fieldNames[hit.match[m].second[f]], json);
      }
      json.push_back(']');
    }
    json.append("},\"stored\":");
    const std::string_view stored = data->storedJson(hit.slot);
    json.append(stored.empty() ? std::string_view("null") : stored);
    json.push_back('}');
  }
  json.push_back(']');
  return json;
}

} // namespace

// An id as JavaScript sends it (JSON.stringify text in "idJson"), or encoded here from "id"
std::string idJsonOf(const JsonValue& step) {
  if (const JsonValue* idJson = step.find("idJson"); idJson != nullptr && idJson->isString()) {
    return idJson->asString();
  }
  return toJson(*step.find("id"));
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: cli <scenario.json>\n";
    return 2;
  }
  const JsonValue scenario = parseJson(readFile(argv[1]));
  auto index = std::make_unique<SearchIndex>(IndexOptions::fromJson(*scenario.find("options")));
  const JsonValue empty;
  for (const auto& step : scenario.find("steps")->items()) {
    const std::string& op = step.find("op")->asString();
    try {
      const auto started = std::chrono::steady_clock::now();
      std::string output = "null";
      if (op == "addAll") {
        index->addAll(*step.find("documents"));
      } else if (op == "addAllFromFile") {
        const JsonValue* layout = step.find("layout");
        const JsonValue* extra = step.find("extraFields");
        output = std::to_string(index->addAllFromFile(
            step.find("path")->asString(),
            layout != nullptr && layout->asString() == "keyed" ? DocumentLayout::Keyed : DocumentLayout::Array,
            extra != nullptr ? *extra : empty));
      } else if (op == "search") {
        const JsonValue* options = step.find("options");
        output = resultsJson(*index, *step.find("query"), options != nullptr ? *options : empty);
      } else if (op == "discard") {
        index->discard(idJsonOf(step));
      } else if (op == "has") {
        output = index->has(idJsonOf(step)) ? "true" : "false";
      } else if (op == "stored") {
        auto stored = index->storedFields(idJsonOf(step));
        output = stored ? *stored : "null";
      } else if (op == "toJSON") {
        output = index->toMiniSearchJson();
      } else if (op == "loadJSON") {
        index->loadMiniSearchJson(step.find("json")->asString());
      } else if (op == "loadJSONFile") {
        index->loadMiniSearchJsonFile(step.find("path")->asString());
      } else if (op == "save") {
        index->saveSnapshot(step.find("path")->asString());
      } else if (op == "load") {
        index->loadSnapshot(step.find("path")->asString());
      } else if (op == "reset") {
        index = std::make_unique<SearchIndex>(IndexOptions::fromJson(*scenario.find("options")));
      } else if (op == "vacuum") {
        index->vacuum();
      } else if (op == "counts") {
        output = "{\"documentCount\":" + std::to_string(index->documentCount()) +
            ",\"termCount\":" + std::to_string(index->termCount()) + ",\"dirtCount\":" + std::to_string(index->dirtCount()) + "}";
      }
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
      std::cout << "{\"ok\":true,\"ms\":" << formatJsNumber(ms) << ",\"value\":" << output << "}\n";
    } catch (const std::exception& error) {
      std::string message;
      writeJsonString(error.what(), message);
      std::cout << "{\"ok\":false,\"error\":" << message << "}\n";
    }
  }
  return 0;
}
