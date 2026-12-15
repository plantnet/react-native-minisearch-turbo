#include "Unicode.h"

#include <algorithm>
#include <iterator>

#include "UnicodeTables.h"

namespace minisearchturbo::unicode {

namespace {

constexpr char32_t kCapitalSigma = 0x03A3;
constexpr char32_t kFinalSigma = 0x03C2;

bool isContinuation(unsigned char byte) {
  return (byte & 0xC0) == 0x80;
}

const char* findMapping(const CodePointMapping* begin, const CodePointMapping* end, char32_t codePoint) {
  const auto* found = std::lower_bound(
      begin, end, codePoint, [](const CodePointMapping& mapping, char32_t value) { return mapping.codePoint < value; });
  if (found == end || found->codePoint != codePoint) {
    return nullptr;
  }
  return found->utf8;
}

// Cased letters, for the final sigma rule: a lowercase mapping exists, or one maps to it
bool isCasedLetter(char32_t codePoint) {
  if (findMapping(std::begin(kLowercase), std::end(kLowercase), codePoint) != nullptr) {
    return true;
  }
  return (codePoint >= U'a' && codePoint <= U'z') || (codePoint >= 0x00DF && codePoint <= 0x024F) ||
      (codePoint >= 0x03AC && codePoint <= 0x03CE) || (codePoint >= 0x0430 && codePoint <= 0x045F);
}

template <typename MapFn>
std::string mapCodePoints(std::string_view text, MapFn&& map) {
  std::string output;
  output.reserve(text.size());
  const char* cursor = text.data();
  const char* end = cursor + text.size();
  char32_t previous = 0;
  while (cursor < end) {
    char32_t codePoint = decodeUtf8(cursor, end);
    char32_t next = 0;
    if (cursor < end) {
      const char* lookahead = cursor;
      next = decodeUtf8(lookahead, end);
    }
    map(output, codePoint, previous, next);
    previous = codePoint;
  }
  return output;
}

} // namespace

char32_t decodeUtf8(const char*& cursor, const char* end) {
  auto lead = static_cast<unsigned char>(*cursor);
  if (lead < 0x80) {
    ++cursor;
    return lead;
  }
  int length = 0;
  char32_t codePoint = 0;
  char32_t minimum = 0;
  if ((lead & 0xE0) == 0xC0) {
    length = 2;
    codePoint = lead & 0x1F;
    minimum = 0x80;
  } else if ((lead & 0xF0) == 0xE0) {
    length = 3;
    codePoint = lead & 0x0F;
    minimum = 0x800;
  } else if ((lead & 0xF8) == 0xF0) {
    length = 4;
    codePoint = lead & 0x07;
    minimum = 0x10000;
  } else {
    ++cursor;
    return kReplacementCharacter;
  }
  if (end - cursor < length) {
    ++cursor;
    return kReplacementCharacter;
  }
  for (int i = 1; i < length; ++i) {
    auto byte = static_cast<unsigned char>(cursor[i]);
    if (!isContinuation(byte)) {
      ++cursor;
      return kReplacementCharacter;
    }
    codePoint = (codePoint << 6) | (byte & 0x3F);
  }
  if (codePoint < minimum || codePoint > 0x10FFFF) {
    ++cursor;
    return kReplacementCharacter;
  }
  cursor += length;
  return codePoint;
}

void appendUtf8(std::string& output, char32_t codePoint) {
  if (codePoint < 0x80) {
    output.push_back(static_cast<char>(codePoint));
  } else if (codePoint < 0x800) {
    output.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
    output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
  } else if (codePoint < 0x10000) {
    output.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
    output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
    output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
  } else {
    output.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
    output.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
    output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
    output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
  }
}

void appendUtf16(std::u16string& output, std::string_view text) {
  const char* cursor = text.data();
  const char* end = cursor + text.size();
  while (cursor < end) {
    char32_t codePoint = decodeUtf8(cursor, end);
    if (codePoint >= 0x10000) {
      codePoint -= 0x10000;
      output.push_back(static_cast<char16_t>(0xD800 + (codePoint >> 10)));
      output.push_back(static_cast<char16_t>(0xDC00 + (codePoint & 0x3FF)));
    } else {
      output.push_back(static_cast<char16_t>(codePoint));
    }
  }
}

size_t utf16Length(std::string_view text) {
  size_t length = 0;
  const char* cursor = text.data();
  const char* end = cursor + text.size();
  while (cursor < end) {
    length += decodeUtf8(cursor, end) >= 0x10000 ? 2 : 1;
  }
  return length;
}

size_t utf8PrefixBytes(std::string_view text, size_t units) {
  const char* cursor = text.data();
  const char* end = cursor + text.size();
  size_t counted = 0;
  while (cursor < end && counted < units) {
    counted += decodeUtf8(cursor, end) >= 0x10000 ? 2 : 1;
  }
  return static_cast<size_t>(cursor - text.data());
}

bool isSeparator(char32_t codePoint) {
  const auto* end = std::end(kSeparatorRanges);
  const auto* found = std::upper_bound(
      std::begin(kSeparatorRanges), end, codePoint, [](char32_t value, const CodePointRange& range) {
        return value < range.first;
      });
  if (found == std::begin(kSeparatorRanges)) {
    return false;
  }
  return codePoint <= std::prev(found)->last;
}

std::string toLowerCase(std::string_view text) {
  return mapCodePoints(text, [](std::string& output, char32_t codePoint, char32_t previous, char32_t next) {
    if (codePoint < 0x80) {
      output.push_back(static_cast<char>(codePoint >= U'A' && codePoint <= U'Z' ? codePoint + 32 : codePoint));
      return;
    }
    if (codePoint == kCapitalSigma && previous != 0 && isCasedLetter(previous) && !isCasedLetter(next)) {
      appendUtf8(output, kFinalSigma);
      return;
    }
    const char* mapped = findMapping(std::begin(kLowercase), std::end(kLowercase), codePoint);
    if (mapped != nullptr) {
      output.append(mapped);
    } else {
      appendUtf8(output, codePoint);
    }
  });
}

std::string foldDiacritics(std::string_view text) {
  return mapCodePoints(text, [](std::string& output, char32_t codePoint, char32_t, char32_t) {
    if (codePoint < 0x80) {
      output.push_back(static_cast<char>(codePoint >= U'A' && codePoint <= U'Z' ? codePoint + 32 : codePoint));
      return;
    }
    // Combining accents typed apart from their letter go too
    if (codePoint >= 0x0300 && codePoint <= 0x036F) {
      return;
    }
    const char* mapped = findMapping(std::begin(kFolded), std::end(kFolded), codePoint);
    if (mapped != nullptr) {
      output.append(mapped);
    } else {
      appendUtf8(output, codePoint);
    }
  });
}

} // namespace minisearchturbo::unicode
