#include "Text.h"

#include <stdexcept>

#include "Unicode.h"

namespace minisearchturbo {

TermProcessor parseTermProcessor(std::string_view name) {
  if (name.empty() || name == "lowercase") {
    return TermProcessor::Lowercase;
  }
  if (name == "foldDiacritics") {
    return TermProcessor::FoldDiacritics;
  }
  if (name == "none") {
    return TermProcessor::None;
  }
  throw std::invalid_argument("MiniSearch: unknown processTerm \"" + std::string(name) + "\"");
}

std::string_view termProcessorName(TermProcessor processor) {
  switch (processor) {
    case TermProcessor::Lowercase:
      return "lowercase";
    case TermProcessor::FoldDiacritics:
      return "foldDiacritics";
    case TermProcessor::None:
      return "none";
  }
  return "lowercase";
}

void tokenize(std::string_view text, std::vector<std::string_view>& tokens) {
  tokens.clear();
  const char* begin = text.data();
  const char* end = begin + text.size();
  const char* tokenStart = begin;
  const char* cursor = begin;
  while (cursor < end) {
    const char* codePointStart = cursor;
    const char32_t codePoint = unicode::decodeUtf8(cursor, end);
    if (!unicode::isSeparator(codePoint)) {
      continue;
    }
    tokens.emplace_back(tokenStart, static_cast<size_t>(codePointStart - tokenStart));
    // A run of separators splits once
    while (cursor < end) {
      const char* next = cursor;
      if (!unicode::isSeparator(unicode::decodeUtf8(next, end))) {
        break;
      }
      cursor = next;
    }
    tokenStart = cursor;
  }
  tokens.emplace_back(tokenStart, static_cast<size_t>(end - tokenStart));
}

std::string processTerm(std::string_view term, TermProcessor processor) {
  switch (processor) {
    case TermProcessor::Lowercase:
      return unicode::toLowerCase(term);
    case TermProcessor::FoldDiacritics:
      return unicode::foldDiacritics(term);
    case TermProcessor::None:
      return std::string(term);
  }
  return std::string(term);
}

} // namespace minisearchturbo
