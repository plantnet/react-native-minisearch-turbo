#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "IndexData.h"
#include "Json.h"
#include "Options.h"

namespace minisearchturbo {

struct SearchHit {
  uint32_t slot = 0;
  double score = 0;
  /** Indices in SearchResults::queryTerms */
  std::vector<uint32_t> queryTerms;
  /** Matched index terms (indices in IndexData terms), each with the ids of the fields it matched in */
  std::vector<std::pair<uint32_t, std::vector<uint16_t>>> match;
};

struct SearchResults {
  std::vector<SearchHit> hits;
  /** The processed query terms the hits refer to */
  std::vector<std::string> queryTerms;
  /** Number of matching documents before `limit` */
  size_t total = 0;
};

/**
 * Runs a MiniSearch query: a string, a query tree ({ queries: [...], combineWith, ...options }) or the
 * wildcard ({ "$wildcard": true }). Scores, combinations and the order of the results follow MiniSearch.
 */
SearchResults search(
    const IndexData& data,
    const IndexOptions& indexOptions,
    const JsonValue& query,
    const JsonValue& searchOptions);

/** Index terms within `maxDistance` edits of `query` (UTF-16 Levenshtein distance), with their distance */
std::vector<std::pair<size_t, uint32_t>> fuzzyTerms(const IndexData& data, std::string_view query, uint32_t maxDistance);

} // namespace minisearchturbo
