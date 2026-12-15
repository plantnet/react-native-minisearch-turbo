#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace minisearchturbo {

/** The native term processors. JavaScript callbacks cannot run on the native threads. */
enum class TermProcessor {
  /** MiniSearch's default: term.toLowerCase() */
  Lowercase,
  /** toLowerCase, accents removed (é → e) and a few letters spelled out (œ → oe, ß → ss) */
  FoldDiacritics,
  /** Terms are kept as they are */
  None,
};

TermProcessor parseTermProcessor(std::string_view name);
std::string_view termProcessorName(TermProcessor processor);

/**
 * MiniSearch's default tokenizer: text.split(/[\n\r\p{Z}\p{P}]+/u). Like String.prototype.split it
 * yields an empty token before a leading separator and after a trailing one.
 */
void tokenize(std::string_view text, std::vector<std::string_view>& tokens);

std::string processTerm(std::string_view term, TermProcessor processor);

} // namespace minisearchturbo
