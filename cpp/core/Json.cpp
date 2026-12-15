#include "Json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__APPLE__)
#include <xlocale.h>
#endif

#include "Unicode.h"

namespace minisearchturbo {

namespace {

constexpr int kMaxDepth = 512;

// Numbers always use '.', whatever locale the host app sets. Bionic and the C library of a process that
// never calls setlocale already do; on Apple platforms the C locale is passed explicitly.
#if defined(__APPLE__)
locale_t cLocale() {
  static const locale_t locale = newlocale(LC_ALL_MASK, "C", nullptr);
  return locale;
}

double parseDouble(const char* text) {
  return strtod_l(text, nullptr, cLocale());
}

void formatScientific(char* buffer, size_t size, int digits, double value) {
  snprintf_l(buffer, size, cLocale(), "%.*e", digits, value);
}
#else
double parseDouble(const char* text) {
  return std::strtod(text, nullptr);
}

void formatScientific(char* buffer, size_t size, int digits, double value) {
  std::snprintf(buffer, size, "%.*e", digits, value);
}
#endif

} // namespace

class JsonParser {
 public:
  explicit JsonParser(std::string_view text) : cursor_(text.data()), end_(text.data() + text.size()) {}

  JsonValue parseDocument() {
    JsonValue value = parseValue(0);
    skipWhitespace();
    if (cursor_ != end_) {
      fail("unexpected trailing characters");
    }
    return value;
  }

  void forEachElement(const std::function<void(std::string_view, const JsonValue&)>& onItem) {
    skipWhitespace();
    if (cursor_ == end_) {
      fail("empty document");
    }
    const char open = *cursor_;
    if (open != '[' && open != '{') {
      fail("expected an array or an object at the top level");
    }
    const bool isObject = open == '{';
    const char close = isObject ? '}' : ']';
    ++cursor_;
    skipWhitespace();
    if (peek() == close) {
      ++cursor_;
    } else {
      std::string key;
      while (true) {
        skipWhitespace();
        if (isObject) {
          key = parseString();
          skipWhitespace();
          expect(':');
        }
        JsonValue value = parseValue(1);
        onItem(key, value);
        skipWhitespace();
        if (peek() == ',') {
          ++cursor_;
          continue;
        }
        expect(close);
        break;
      }
    }
    skipWhitespace();
    if (cursor_ != end_) {
      fail("unexpected trailing characters");
    }
  }

 private:
  const char* cursor_;
  const char* end_;

  [[noreturn]] void fail(const char* message) const {
    throw JsonError(std::string("Invalid JSON: ") + message);
  }

  char peek() const { return cursor_ < end_ ? *cursor_ : '\0'; }

  void expect(char character) {
    if (peek() != character) {
      std::string message = "expected '";
      message.push_back(character);
      message.push_back('\'');
      throw JsonError("Invalid JSON: " + message);
    }
    ++cursor_;
  }

  void skipWhitespace() {
    while (cursor_ < end_ && (*cursor_ == ' ' || *cursor_ == '\n' || *cursor_ == '\r' || *cursor_ == '\t')) {
      ++cursor_;
    }
  }

  void expectLiteral(const char* literal) {
    const size_t length = std::strlen(literal);
    if (static_cast<size_t>(end_ - cursor_) < length || std::memcmp(cursor_, literal, length) != 0) {
      fail("unknown literal");
    }
    cursor_ += length;
  }

  JsonValue parseValue(int depth) {
    if (depth > kMaxDepth) {
      fail("nested too deeply");
    }
    skipWhitespace();
    JsonValue value;
    switch (peek()) {
      case '{':
        ++cursor_;
        value.type_ = JsonValue::Type::Object;
        skipWhitespace();
        if (peek() == '}') {
          ++cursor_;
          return value;
        }
        while (true) {
          skipWhitespace();
          std::string key = parseString();
          skipWhitespace();
          expect(':');
          JsonValue member = parseValue(depth + 1);
          value.members_.emplace_back(std::move(key), std::move(member));
          skipWhitespace();
          if (peek() == ',') {
            ++cursor_;
            continue;
          }
          expect('}');
          return value;
        }
      case '[':
        ++cursor_;
        value.type_ = JsonValue::Type::Array;
        skipWhitespace();
        if (peek() == ']') {
          ++cursor_;
          return value;
        }
        while (true) {
          value.items_.push_back(parseValue(depth + 1));
          skipWhitespace();
          if (peek() == ',') {
            ++cursor_;
            continue;
          }
          expect(']');
          return value;
        }
      case '"':
        value.type_ = JsonValue::Type::String;
        value.string_ = parseString();
        return value;
      case 't':
        expectLiteral("true");
        value.type_ = JsonValue::Type::Bool;
        value.bool_ = true;
        return value;
      case 'f':
        expectLiteral("false");
        value.type_ = JsonValue::Type::Bool;
        return value;
      case 'n':
        expectLiteral("null");
        return value;
      default:
        value.type_ = JsonValue::Type::Number;
        value.number_ = parseNumber();
        return value;
    }
  }

  double parseNumber() {
    const char* start = cursor_;
    if (peek() == '-') {
      ++cursor_;
    }
    if (peek() == '0') {
      ++cursor_;
    } else if (peek() >= '1' && peek() <= '9') {
      while (peek() >= '0' && peek() <= '9') {
        ++cursor_;
      }
    } else {
      fail("unexpected character");
    }
    if (peek() == '.') {
      ++cursor_;
      if (!(peek() >= '0' && peek() <= '9')) {
        fail("malformed number");
      }
      while (peek() >= '0' && peek() <= '9') {
        ++cursor_;
      }
    }
    if (peek() == 'e' || peek() == 'E') {
      ++cursor_;
      if (peek() == '+' || peek() == '-') {
        ++cursor_;
      }
      if (!(peek() >= '0' && peek() <= '9')) {
        fail("malformed number");
      }
      while (peek() >= '0' && peek() <= '9') {
        ++cursor_;
      }
    }
    std::string number(start, cursor_);
    return parseDouble(number.c_str());
  }

  unsigned parseHex4() {
    if (end_ - cursor_ < 4) {
      fail("truncated unicode escape");
    }
    unsigned value = 0;
    for (int i = 0; i < 4; ++i) {
      const char character = cursor_[i];
      value <<= 4;
      if (character >= '0' && character <= '9') {
        value |= static_cast<unsigned>(character - '0');
      } else if (character >= 'a' && character <= 'f') {
        value |= static_cast<unsigned>(character - 'a' + 10);
      } else if (character >= 'A' && character <= 'F') {
        value |= static_cast<unsigned>(character - 'A' + 10);
      } else {
        fail("malformed unicode escape");
      }
    }
    cursor_ += 4;
    return value;
  }

  std::string parseString() {
    expect('"');
    std::string output;
    while (true) {
      const char* runStart = cursor_;
      while (cursor_ < end_ && *cursor_ != '"' && *cursor_ != '\\') {
        if (static_cast<unsigned char>(*cursor_) < 0x20) {
          fail("control character in string");
        }
        ++cursor_;
      }
      output.append(runStart, cursor_);
      if (cursor_ >= end_) {
        fail("unterminated string");
      }
      if (*cursor_ == '"') {
        ++cursor_;
        return output;
      }
      ++cursor_;
      if (cursor_ >= end_) {
        fail("unterminated string");
      }
      const char escape = *cursor_++;
      switch (escape) {
        case '"':
          output.push_back('"');
          break;
        case '\\':
          output.push_back('\\');
          break;
        case '/':
          output.push_back('/');
          break;
        case 'b':
          output.push_back('\b');
          break;
        case 'f':
          output.push_back('\f');
          break;
        case 'n':
          output.push_back('\n');
          break;
        case 'r':
          output.push_back('\r');
          break;
        case 't':
          output.push_back('\t');
          break;
        case 'u': {
          char32_t codePoint = parseHex4();
          if (codePoint >= 0xD800 && codePoint <= 0xDBFF && end_ - cursor_ >= 6 && cursor_[0] == '\\' &&
              cursor_[1] == 'u') {
            const char* save = cursor_;
            cursor_ += 2;
            const unsigned low = parseHex4();
            if (low >= 0xDC00 && low <= 0xDFFF) {
              codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (low - 0xDC00);
            } else {
              cursor_ = save;
            }
          }
          unicode::appendUtf8(output, codePoint);
          break;
        }
        default:
          fail("unknown escape");
      }
    }
  }
};

JsonValue JsonValue::makeString(std::string text) {
  JsonValue value;
  value.type_ = Type::String;
  value.string_ = std::move(text);
  return value;
}

const JsonValue* JsonValue::find(std::string_view key) const {
  for (auto it = members_.rbegin(); it != members_.rend(); ++it) {
    if (it->first == key) {
      return &it->second;
    }
  }
  return nullptr;
}

JsonValue parseJson(std::string_view text) {
  return JsonParser(text).parseDocument();
}

void forEachTopLevelElement(
    std::string_view text,
    const std::function<void(std::string_view key, const JsonValue& value)>& onItem) {
  JsonParser(text).forEachElement(onItem);
}

std::string formatJsNumber(double value) {
  if (std::isnan(value)) {
    return "NaN";
  }
  if (std::isinf(value)) {
    return value > 0 ? "Infinity" : "-Infinity";
  }
  if (value == 0) {
    return "0";
  }
  std::string sign = value < 0 ? "-" : "";
  const double magnitude = std::fabs(value);

  // Shortest digits that read back as the same double
  char buffer[40];
  int precision = 1;
  for (; precision <= 17; ++precision) {
    formatScientific(buffer, sizeof(buffer), precision - 1, magnitude);
    if (parseDouble(buffer) == magnitude) {
      break;
    }
  }
  std::string scientific(buffer);
  const size_t exponentAt = scientific.find('e');
  std::string digits;
  for (size_t i = 0; i < exponentAt; ++i) {
    if (scientific[i] != '.') {
      digits.push_back(scientific[i]);
    }
  }
  while (digits.size() > 1 && digits.back() == '0') {
    digits.pop_back();
  }
  const int exponent = std::atoi(scientific.c_str() + exponentAt + 1);
  const int k = static_cast<int>(digits.size());
  const int n = exponent + 1;

  std::string result;
  if (k <= n && n <= 21) {
    result = digits + std::string(static_cast<size_t>(n - k), '0');
  } else if (0 < n && n <= 21) {
    result = digits.substr(0, static_cast<size_t>(n)) + "." + digits.substr(static_cast<size_t>(n));
  } else if (-6 < n && n <= 0) {
    result = "0." + std::string(static_cast<size_t>(-n), '0') + digits;
  } else {
    result = digits.substr(0, 1);
    if (k > 1) {
      result += "." + digits.substr(1);
    }
    result += (n - 1 >= 0 ? "e+" : "e-") + std::to_string(std::abs(n - 1));
  }
  return sign + result;
}

void writeJsonString(std::string_view text, std::string& output) {
  static constexpr char kHex[] = "0123456789abcdef";
  output.push_back('"');
  for (size_t at = 0; at < text.size(); ++at) {
    const char character = text[at];
    const auto byte = static_cast<unsigned char>(character);
    // A lone surrogate (WTF-8 bytes ED A0-BF xx) is escaped as JSON.stringify escapes it
    if (byte == 0xED && at + 2 < text.size() && (static_cast<unsigned char>(text[at + 1]) & 0xE0) == 0xA0) {
      const unsigned codeUnit = 0xD000u | ((static_cast<unsigned char>(text[at + 1]) & 0x3Fu) << 6) |
          (static_cast<unsigned char>(text[at + 2]) & 0x3Fu);
      output.append("\\u");
      output.push_back(kHex[(codeUnit >> 12) & 0xF]);
      output.push_back(kHex[(codeUnit >> 8) & 0xF]);
      output.push_back(kHex[(codeUnit >> 4) & 0xF]);
      output.push_back(kHex[codeUnit & 0xF]);
      at += 2;
      continue;
    }
    switch (character) {
      case '"':
        output.append("\\\"");
        break;
      case '\\':
        output.append("\\\\");
        break;
      case '\b':
        output.append("\\b");
        break;
      case '\f':
        output.append("\\f");
        break;
      case '\n':
        output.append("\\n");
        break;
      case '\r':
        output.append("\\r");
        break;
      case '\t':
        output.append("\\t");
        break;
      default:
        if (byte < 0x20) {
          output.append("\\u00");
          output.push_back(kHex[byte >> 4]);
          output.push_back(kHex[byte & 0xF]);
        } else {
          output.push_back(character);
        }
    }
  }
  output.push_back('"');
}

void writeJson(const JsonValue& value, std::string& output) {
  switch (value.type()) {
    case JsonValue::Type::Null:
      output.append("null");
      break;
    case JsonValue::Type::Bool:
      output.append(value.asBool() ? "true" : "false");
      break;
    case JsonValue::Type::Number:
      if (std::isfinite(value.asNumber())) {
        output.append(formatJsNumber(value.asNumber()));
      } else {
        output.append("null");
      }
      break;
    case JsonValue::Type::String:
      writeJsonString(value.asString(), output);
      break;
    case JsonValue::Type::Array: {
      output.push_back('[');
      bool isFirst = true;
      for (const auto& item : value.items()) {
        if (!isFirst) {
          output.push_back(',');
        }
        isFirst = false;
        writeJson(item, output);
      }
      output.push_back(']');
      break;
    }
    case JsonValue::Type::Object: {
      output.push_back('{');
      bool isFirst = true;
      for (const auto& [key, member] : value.members()) {
        if (!isFirst) {
          output.push_back(',');
        }
        isFirst = false;
        writeJsonString(key, output);
        output.push_back(':');
        writeJson(member, output);
      }
      output.push_back('}');
      break;
    }
  }
}

std::string toJson(const JsonValue& value) {
  std::string output;
  writeJson(value, output);
  return output;
}

std::string stringifyField(const JsonValue& value) {
  switch (value.type()) {
    case JsonValue::Type::Null:
      return "";
    case JsonValue::Type::Bool:
      return value.asBool() ? "true" : "false";
    case JsonValue::Type::Number:
      return formatJsNumber(value.asNumber());
    case JsonValue::Type::String:
      return value.asString();
    case JsonValue::Type::Array: {
      // Array.prototype.toString: items joined with commas, null items empty
      std::string output;
      bool isFirst = true;
      for (const auto& item : value.items()) {
        if (!isFirst) {
          output.push_back(',');
        }
        isFirst = false;
        output.append(stringifyField(item));
      }
      return output;
    }
    case JsonValue::Type::Object:
      return "[object Object]";
  }
  return "";
}

} // namespace minisearchturbo
