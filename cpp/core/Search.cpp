#include "Search.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <optional>
#include <string>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "Text.h"
#include "Unicode.h"

namespace minisearchturbo {

namespace {

// Longer query terms are matched exactly and by prefix only: the Levenshtein matrix grows with their square
constexpr size_t kMaxFuzzyQueryLength = 256;

struct RawResult {
  std::vector<SearchHit> hits;
  std::vector<bool> isRemoved;
  std::unordered_map<uint32_t, size_t> positions;

  SearchHit* find(uint32_t slot) {
    const auto found = positions.find(slot);
    return found == positions.end() || isRemoved[found->second] ? nullptr : &hits[found->second];
  }

  SearchHit& append(SearchHit hit) {
    positions[hit.slot] = hits.size();
    hits.push_back(std::move(hit));
    isRemoved.push_back(false);
    return hits.back();
  }

  void remove(uint32_t slot) {
    const auto found = positions.find(slot);
    if (found != positions.end()) {
      isRemoved[found->second] = true;
      positions.erase(found);
    }
  }

  template <typename Fn>
  void forEach(Fn&& fn) {
    for (size_t i = 0; i < hits.size(); ++i) {
      if (!isRemoved[i]) {
        fn(hits[i]);
      }
    }
  }
};

void assignUniqueTerm(std::vector<uint32_t>& target, uint32_t term) {
  if (std::find(target.begin(), target.end(), term) == target.end()) {
    target.push_back(term);
  }
}

/** Object.assign(target.match, source.match) */
void assignMatch(
    std::vector<std::pair<uint32_t, std::vector<uint16_t>>>& target,
    const std::vector<std::pair<uint32_t, std::vector<uint16_t>>>& source) {
  for (const auto& [term, fields] : source) {
    const uint32_t key = term;
    auto found = std::find_if(target.begin(), target.end(), [key](const auto& entry) { return entry.first == key; });
    if (found != target.end()) {
      found->second = fields;
    } else {
      target.emplace_back(term, fields);
    }
  }
}

RawResult combineOr(RawResult a, RawResult& b) {
  b.forEach([&a](SearchHit& hit) {
    SearchHit* existing = a.find(hit.slot);
    if (existing == nullptr) {
      a.append(std::move(hit));
      return;
    }
    existing->score += hit.score;
    assignMatch(existing->match, hit.match);
    for (const uint32_t term : hit.queryTerms) {
      assignUniqueTerm(existing->queryTerms, term);
    }
  });
  return a;
}

RawResult combineAnd(RawResult& a, RawResult& b) {
  RawResult combined;
  b.forEach([&a, &combined](SearchHit& hit) {
    SearchHit* existing = a.find(hit.slot);
    if (existing == nullptr) {
      return;
    }
    SearchHit merged;
    merged.slot = hit.slot;
    merged.score = existing->score + hit.score;
    merged.queryTerms = existing->queryTerms;
    for (const uint32_t term : hit.queryTerms) {
      assignUniqueTerm(merged.queryTerms, term);
    }
    merged.match = existing->match;
    assignMatch(merged.match, hit.match);
    combined.append(std::move(merged));
  });
  return combined;
}

RawResult combine(std::vector<RawResult>& results, Combination combination) {
  if (results.empty()) {
    return {};
  }
  RawResult accumulated = std::move(results.front());
  for (size_t i = 1; i < results.size(); ++i) {
    switch (combination) {
      case Combination::Or:
        accumulated = combineOr(std::move(accumulated), results[i]);
        break;
      case Combination::And:
        accumulated = combineAnd(accumulated, results[i]);
        break;
      case Combination::AndNot:
        results[i].forEach([&accumulated](const SearchHit& hit) { accumulated.remove(hit.slot); });
        break;
    }
  }
  return accumulated;
}

double bm25Score(
    double termFrequency,
    double matchingCount,
    double totalCount,
    double fieldLength,
    double averageFieldLength,
    const BM25Params& params) {
  const double inverseDocumentFrequency = std::log(1 + (totalCount - matchingCount + 0.5) / (matchingCount + 0.5));
  return inverseDocumentFrequency *
      (params.d +
       termFrequency * (params.k + 1) /
           (termFrequency + params.k * (1 - params.b + params.b * fieldLength / averageFieldLength)));
}

bool isWildcardQuery(const JsonValue& query) {
  const JsonValue* marker = query.isObject() ? query.find("$wildcard") : nullptr;
  return marker != nullptr && marker->isBool() && marker->asBool();
}

class QueryRunner {
 public:
  QueryRunner(const IndexData& data, const IndexOptions& indexOptions, SearchResults& output)
      : data_(data), indexOptions_(indexOptions), output_(output) {}

  /**
   * @param treeCombination the combineWith of the search call and of the enclosing query objects only: as in
   *        MiniSearch, the index-level combineWith applies to the terms of a string, never to a query object
   */
  RawResult run(const JsonValue& query, const SearchOptions& options, std::optional<Combination> treeCombination) {
    if (isWildcardQuery(query)) {
      return wildcard();
    }
    if (query.isObject()) {
      SearchOptions nodeOptions = options;
      nodeOptions.merge(query);
      // An own combineWith, even undefined (null), replaces the inherited one, as an object spread does
      if (const JsonValue* combineWith = query.find("combineWith"); combineWith != nullptr) {
        treeCombination = combineWith->isNull() ? std::nullopt : std::optional<Combination>(nodeOptions.combineWith);
      }
      const JsonValue* queries = query.find("queries");
      if (queries == nullptr || !queries->isArray()) {
        throw std::invalid_argument("MiniSearch: a query object needs \"queries\"");
      }
      std::vector<RawResult> results;
      results.reserve(queries->items().size());
      for (const auto& subquery : queries->items()) {
        results.push_back(run(subquery, nodeOptions, treeCombination));
      }
      return combine(results, treeCombination.value_or(Combination::Or));
    }
    if (!query.isString()) {
      throw std::invalid_argument("MiniSearch: a query must be a string, a query object or the wildcard");
    }

    tokenize(query.asString(), tokens_);
    std::vector<std::string> terms;
    for (const auto token : tokens_) {
      std::string term = processTerm(token, indexOptions_.processTerm);
      if (!term.empty()) {
        terms.push_back(std::move(term));
      }
    }
    std::vector<RawResult> results;
    results.reserve(terms.size());
    for (size_t i = 0; i < terms.size(); ++i) {
      const bool isPrefix =
          options.prefix == PrefixMode::All || (options.prefix == PrefixMode::Last && i + 1 == terms.size());
      results.push_back(runTerm(terms[i], isPrefix, options));
    }
    return combine(results, options.combineWith);
  }

 private:
  const IndexData& data_;
  const IndexOptions& indexOptions_;
  SearchResults& output_;
  std::vector<std::string_view> tokens_;

  RawResult wildcard() {
    RawResult result;
    for (uint32_t slot = 0; slot < data_.slotCount; ++slot) {
      if (data_.alive[slot] != 0) {
        SearchHit hit;
        hit.slot = slot;
        hit.score = 1;
        result.append(std::move(hit));
      }
    }
    return result;
  }

  uint32_t internQueryTerm(const std::string& term) {
    auto& terms = output_.queryTerms;
    const auto found = std::find(terms.begin(), terms.end(), term);
    if (found != terms.end()) {
      return static_cast<uint32_t>(found - terms.begin());
    }
    terms.push_back(term);
    return static_cast<uint32_t>(terms.size() - 1);
  }

  RawResult runTerm(const std::string& term, bool isPrefix, const SearchOptions& options) {
    // Field boosts, in the order of the searched fields; a boost of 0 counts as 1, and a field listed twice
    // counts once, as MiniSearch's boosts object does
    std::vector<std::pair<int, double>> boosts;
    const auto& fields = options.fields ? *options.fields : indexOptions_.fields;
    for (size_t i = 0; i < fields.size(); ++i) {
      const std::string& field = fields[i];
      if (std::find(fields.begin(), fields.begin() + static_cast<std::ptrdiff_t>(i), field) !=
          fields.begin() + static_cast<std::ptrdiff_t>(i)) {
        continue;
      }
      double boost = 1;
      for (const auto& [name, factor] : options.boost) {
        if (name == field) {
          boost = factor;
        }
      }
      boosts.emplace_back(data_.fieldId(field), boost == 0 ? 1 : boost);
    }

    RawResult result;
    const uint32_t queryTerm = internQueryTerm(term);
    const int64_t exact = data_.findTerm(term);
    if (exact >= 0) {
      addTermResults(queryTerm, static_cast<size_t>(exact), 1, boosts, options.bm25, result);
    }

    const size_t termLength = unicode::utf16Length(term);
    std::pair<size_t, size_t> prefixRange{0, 0};
    if (isPrefix) {
      prefixRange = data_.prefixRange(term);
      for (size_t index = prefixRange.first; index < prefixRange.second; ++index) {
        const auto length = static_cast<double>(unicode::utf16Length(data_.term(index)));
        const double distance = length - static_cast<double>(termLength);
        if (distance == 0) {
          continue;
        }
        const double weight = options.prefixWeight * length / (length + 0.3 * distance);
        addTermResults(queryTerm, index, weight, boosts, options.bm25, result);
      }
    }

    if (options.fuzzy > 0 && termLength >= options.fuzzyMinLength && termLength <= kMaxFuzzyQueryLength) {
      const double requestedDistance = options.fuzzy < 1
          ? std::min(options.maxFuzzy, std::floor(static_cast<double>(termLength) * options.fuzzy + 0.5))
          : options.fuzzy;
      const double maxDistance = std::min(requestedDistance, static_cast<double>(kMaxFuzzyDistance));
      if (maxDistance >= 1) {
        for (const auto& [index, distance] : fuzzyTerms(data_, term, static_cast<uint32_t>(maxDistance))) {
          // A prefix match is always scored as a prefix match
          if (distance == 0 || (index >= prefixRange.first && index < prefixRange.second)) {
            continue;
          }
          const auto length = static_cast<double>(unicode::utf16Length(data_.term(index)));
          const double weight = options.fuzzyWeight * length / (length + distance);
          addTermResults(queryTerm, index, weight, boosts, options.bm25, result);
        }
      }
    }
    return result;
  }

  void addTermResults(
      uint32_t queryTerm,
      size_t termIndex,
      double weight,
      const std::vector<std::pair<int, double>>& boosts,
      const BM25Params& bm25,
      RawResult& result) {
    const uint64_t first = data_.postingOffsets[termIndex];
    const uint64_t last = data_.postingOffsets[termIndex + 1];
    for (const auto& [fieldId, fieldBoost] : boosts) {
      if (fieldId < 0) {
        continue;
      }
      // Postings are sorted by field: find this field's run
      uint64_t start = first;
      while (start < last && data_.postingFields[start] < fieldId) {
        ++start;
      }
      uint64_t end = start;
      while (end < last && data_.postingFields[end] == fieldId) {
        ++end;
      }
      if (start == end) {
        continue;
      }
      const double matchingCount = static_cast<double>(end - start);
      const double averageFieldLength = data_.averageFieldLength[static_cast<size_t>(fieldId)];
      for (uint64_t at = start; at < end; ++at) {
        const uint32_t slot = data_.postingSlots[at];
        const uint32_t storedLength = data_.fieldLength(slot, static_cast<size_t>(fieldId));
        const double fieldLength = storedLength == kAbsentFieldLength ? 0 : storedLength;
        const double rawScore = bm25Score(
            data_.postingFrequencies[at], matchingCount, data_.documentCount, fieldLength, averageFieldLength, bm25);
        const double weightedScore = weight * fieldBoost * rawScore;

        SearchHit* hit = result.find(slot);
        if (hit == nullptr) {
          SearchHit created;
          created.slot = slot;
          created.score = weightedScore;
          created.queryTerms.push_back(queryTerm);
          created.match.emplace_back(static_cast<uint32_t>(termIndex), std::vector<uint16_t>{static_cast<uint16_t>(fieldId)});
          result.append(std::move(created));
          continue;
        }
        hit->score += weightedScore;
        assignUniqueTerm(hit->queryTerms, queryTerm);
        auto found = std::find_if(hit->match.begin(), hit->match.end(), [termIndex](const auto& entry) {
          return entry.first == termIndex;
        });
        if (found != hit->match.end()) {
          found->second.push_back(static_cast<uint16_t>(fieldId));
        } else {
          hit->match.emplace_back(static_cast<uint32_t>(termIndex), std::vector<uint16_t>{static_cast<uint16_t>(fieldId)});
        }
      }
    }
  }
};

/** Whether JavaScript treats this property key as an array index, listing it first in Object.keys */
bool isArrayIndexKey(std::string_view key) {
  if (key.empty() || key.size() > 10 || (key.size() > 1 && key[0] == '0')) {
    return false;
  }
  uint64_t value = 0;
  for (const char character : key) {
    if (character < '0' || character > '9') {
      return false;
    }
    value = value * 10 + static_cast<uint64_t>(character - '0');
  }
  return value < 4294967295ULL;
}

/** Orders the matched terms as Object.keys(match) lists them in MiniSearch: array indices first, ascending */
void orderMatchLikeObjectKeys(const IndexData& data, SearchHit& hit) {
  const auto indexValue = [&data](uint32_t term) { return std::stoull(std::string(data.term(term))); };
  std::stable_sort(hit.match.begin(), hit.match.end(), [&](const auto& a, const auto& b) {
    const bool isAIndex = isArrayIndexKey(data.term(a.first));
    const bool isBIndex = isArrayIndexKey(data.term(b.first));
    if (isAIndex != isBIndex) {
      return isAIndex;
    }
    return isAIndex && indexValue(a.first) < indexValue(b.first);
  });
}

bool passesFilters(
    const IndexData& data,
    const IndexOptions& indexOptions,
    const std::vector<FilterClause>& filters,
    uint32_t slot) {
  for (const auto& clause : filters) {
    const auto& values = data.filterColumn(clause.field, indexOptions.idField)[slot];
    bool isMatch = false;
    for (const auto& value : values) {
      if (!clause.hasIn && !clause.hasPrefixes) {
        isMatch = true;
      }
      for (const auto& candidate : clause.in) {
        isMatch = isMatch || value == candidate;
      }
      for (const auto& prefix : clause.prefixes) {
        isMatch = isMatch || value.compare(0, prefix.size(), prefix) == 0;
      }
      if (isMatch) {
        break;
      }
    }
    if (!isMatch) {
      return false;
    }
  }
  return true;
}

} // namespace

std::vector<std::pair<size_t, uint32_t>> fuzzyTerms(const IndexData& data, std::string_view query, uint32_t maxDistance) {
  std::vector<std::pair<size_t, uint32_t>> matches;
  std::u16string queryUnits;
  unicode::appendUtf16(queryUnits, query);
  const size_t columns = queryUnits.size() + 1;
  const size_t maxLength = queryUnits.size() + maxDistance;
  std::vector<uint32_t> matrix((maxLength + 1) * columns);
  for (size_t j = 0; j < columns; ++j) {
    matrix[j] = static_cast<uint32_t>(j);
  }

  std::u16string current;
  std::u16string previous;
  size_t validRows = 0;
  const size_t termCount = data.termCount();
  size_t index = 0;
  while (index < termCount) {
    const std::string_view term = data.term(index);
    current.clear();
    unicode::appendUtf16(current, term);

    size_t commonLength = 0;
    const size_t limit = std::min({current.size(), previous.size(), validRows});
    while (commonLength < limit && current[commonLength] == previous[commonLength]) {
      ++commonLength;
    }

    size_t row = commonLength;
    size_t prunedAt = 0;
    const size_t lastRow = std::min(current.size(), maxLength);
    while (row < lastRow) {
      ++row;
      uint32_t* thisRow = &matrix[row * columns];
      const uint32_t* previousRow = thisRow - columns;
      thisRow[0] = static_cast<uint32_t>(row);
      uint32_t rowMinimum = thisRow[0];
      const char16_t character = current[row - 1];
      for (size_t j = 1; j < columns; ++j) {
        const uint32_t replace = previousRow[j - 1] + (character == queryUnits[j - 1] ? 0 : 1);
        const uint32_t remove = previousRow[j] + 1;
        const uint32_t insert = thisRow[j - 1] + 1;
        const uint32_t distance = std::min({replace, remove, insert});
        thisRow[j] = distance;
        rowMinimum = std::min(rowMinimum, distance);
      }
      if (rowMinimum > maxDistance) {
        prunedAt = row;
        break;
      }
    }

    previous.swap(current);
    if (prunedAt > 0 || previous.size() > maxLength) {
      // No term starting with these characters can match: skip them all
      const size_t prefixUnits = prunedAt > 0 ? prunedAt : maxLength + 1;
      validRows = prefixUnits - 1;
      const std::string_view prefix = term.substr(0, unicode::utf8PrefixBytes(term, prefixUnits));
      index = std::max(index + 1, data.prefixRange(prefix).second);
      continue;
    }
    validRows = row;
    const uint32_t distance = matrix[previous.size() * columns + columns - 1];
    if (distance <= maxDistance) {
      matches.emplace_back(index, distance);
    }
    ++index;
  }
  return matches;
}

SearchResults search(
    const IndexData& data,
    const IndexOptions& indexOptions,
    const JsonValue& query,
    const JsonValue& searchOptions) {
  SearchOptions options;
  options.merge(indexOptions.searchOptions);
  options.merge(searchOptions);

  SearchResults output;
  QueryRunner runner(data, indexOptions, output);
  // Tree nodes combine with the search call's combineWith only, OR by default
  std::optional<Combination> callCombination;
  if (const JsonValue* combineWith = searchOptions.isObject() ? searchOptions.find("combineWith") : nullptr;
      combineWith != nullptr && !combineWith->isNull()) {
    SearchOptions callOptions;
    callOptions.merge(searchOptions);
    callCombination = callOptions.combineWith;
  }
  RawResult raw = runner.run(query, options, callCombination);

  std::vector<SearchHit> hits;
  hits.reserve(raw.positions.size());
  raw.forEach([&](SearchHit& hit) {
    const size_t quality = hit.queryTerms.empty() ? 1 : hit.queryTerms.size();
    hit.score *= static_cast<double>(quality);
    if (options.filter.empty() || passesFilters(data, indexOptions, options.filter, hit.slot)) {
      hits.push_back(std::move(hit));
    }
  });
  output.total = hits.size();

  // Sorted by score, ties in the order MiniSearch finds them (its sort is stable)
  std::vector<uint32_t> order(hits.size());
  std::iota(order.begin(), order.end(), 0);
  const auto byScore = [&hits](uint32_t a, uint32_t b) {
    return hits[a].score != hits[b].score ? hits[a].score > hits[b].score : a < b;
  };
  const bool isWildcard = isWildcardQuery(query);
  const size_t kept = options.limit > 0 ? std::min<size_t>(options.limit, hits.size()) : hits.size();
  if (!isWildcard) {
    if (kept < hits.size()) {
      std::partial_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(kept), order.end(), byScore);
    } else {
      std::sort(order.begin(), order.end(), byScore);
    }
  }
  output.hits.reserve(kept);
  for (size_t i = 0; i < kept; ++i) {
    output.hits.push_back(std::move(hits[order[i]]));
    orderMatchLikeObjectKeys(data, output.hits.back());
  }
  return output;
}

} // namespace minisearchturbo
