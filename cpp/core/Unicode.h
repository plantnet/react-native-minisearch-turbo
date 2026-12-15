#pragma once

#include <string>
#include <string_view>

namespace minisearchturbo::unicode {

inline constexpr char32_t kReplacementCharacter = 0xFFFD;

/**
 * Decodes the code point at `cursor` and moves `cursor` past it. Invalid bytes decode to U+FFFD, one
 * byte at a time. Encoded surrogates (WTF-8) are accepted, as JavaScript strings may hold them.
 */
char32_t decodeUtf8(const char*& cursor, const char* end);

void appendUtf8(std::string& output, char32_t codePoint);

/** Appends the UTF-16 code units of `text`, as a JavaScript string would hold them */
void appendUtf16(std::u16string& output, std::string_view text);

/** The JavaScript `length` of `text`: its number of UTF-16 code units */
size_t utf16Length(std::string_view text);

/** Byte length of the first `units` UTF-16 code units of `text` */
size_t utf8PrefixBytes(std::string_view text, size_t units);

/** Whether MiniSearch's default tokenizer splits on this code point: /[\n\r\p{Z}\p{P}]/u */
bool isSeparator(char32_t codePoint);

/** String.prototype.toLowerCase, Greek final sigma included */
std::string toLowerCase(std::string_view text);

/** toLowerCase, then accents removed and a few letters spelled out (æ → ae, ß → ss) */
std::string foldDiacritics(std::string_view text);

} // namespace minisearchturbo::unicode
