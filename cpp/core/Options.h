#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Json.h"
#include "Text.h"

namespace minisearchturbo {

/** Options of the MiniSearch constructor that the native engine supports */
struct IndexOptions {
  std::vector<std::string> fields;
  std::string idField = "id";
  std::vector<std::string> storeFields;
  TermProcessor processTerm = TermProcessor::Lowercase;
  /** Default search options, as a JSON object (MiniSearch's `searchOptions`) */
  JsonValue searchOptions;

  static IndexOptions fromJson(const JsonValue& json);
};

struct BM25Params {
  double k = 1.2;
  double b = 0.7;
  double d = 0.5;
};

enum class Combination { Or, And, AndNot };

enum class PrefixMode {
  None,
  All,
  /** Only the last term of the query, as MiniSearch's autoSuggest does */
  Last,
};

/**
 * A declarative filter clause: the document passes when one of its values is in `in` or starts with one of
 * `prefixes`. A list that is given but empty matches nothing; with neither list, any value passes.
 */
struct FilterClause {
  std::string field;
  std::vector<std::string> in;
  std::vector<std::string> prefixes;
  bool hasIn = false;
  bool hasPrefixes = false;
};

/** MiniSearch search options, with declarative stand-ins for its callbacks */
struct SearchOptions {
  std::optional<std::vector<std::string>> fields;
  std::vector<std::pair<std::string, double>> boost;
  PrefixMode prefix = PrefixMode::None;
  /** 0: off. Below 1: share of the term length. 1 or more: edit distance (capped by kMaxFuzzyDistance). */
  double fuzzy = 0;
  /** Fuzzy only applies to terms at least this long (in UTF-16 units) */
  uint32_t fuzzyMinLength = 0;
  double maxFuzzy = 6;
  double fuzzyWeight = 0.45;
  double prefixWeight = 0.375;
  Combination combineWith = Combination::Or;
  BM25Params bm25;
  std::vector<FilterClause> filter;
  /** Keep the best `limit` results only, 0 for all */
  uint32_t limit = 0;

  /**
   * Applies the keys present in `json` over these options, as MiniSearch's object spread does: a null value
   * (an explicit undefined in JavaScript) restores the default, and `weights` / `bm25` objects replace the
   * whole setting, their missing keys taking the defaults.
   */
  void merge(const JsonValue& json);
};

/** Largest edit distance of a fuzzy search, as MiniSearch's Uint8Array Levenshtein matrix allows */
inline constexpr uint32_t kMaxFuzzyDistance = 255;

} // namespace minisearchturbo
