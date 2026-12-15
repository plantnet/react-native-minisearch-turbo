#pragma once

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace minisearchturbo {

class JsonError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/** A parsed JSON value. Object members keep their order, as JavaScript objects do for string keys. */
class JsonValue {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };

  JsonValue() = default;
  static JsonValue makeString(std::string text);

  Type type() const { return type_; }
  bool isNull() const { return type_ == Type::Null; }
  bool isString() const { return type_ == Type::String; }
  bool isNumber() const { return type_ == Type::Number; }
  bool isBool() const { return type_ == Type::Bool; }
  bool isArray() const { return type_ == Type::Array; }
  bool isObject() const { return type_ == Type::Object; }

  bool asBool() const { return bool_; }
  double asNumber() const { return number_; }
  const std::string& asString() const { return string_; }
  const std::vector<JsonValue>& items() const { return items_; }
  const std::vector<std::pair<std::string, JsonValue>>& members() const { return members_; }

  /** The member named `key`, or nullptr. The last one wins when a key repeats, as in JSON.parse. */
  const JsonValue* find(std::string_view key) const;

 private:
  friend class JsonParser;

  Type type_ = Type::Null;
  bool bool_ = false;
  double number_ = 0;
  std::string string_;
  std::vector<JsonValue> items_;
  std::vector<std::pair<std::string, JsonValue>> members_;
};

/** Parses UTF-8 JSON text as JSON.parse does. Throws JsonError on malformed input. */
JsonValue parseJson(std::string_view text);

/**
 * Parses a top-level array or object one element at a time, so a large document never lives in
 * memory as a whole tree. `onItem` receives the member key (empty for an array item) and the value.
 */
void forEachTopLevelElement(
    std::string_view text,
    const std::function<void(std::string_view key, const JsonValue& value)>& onItem);

/** Number::toString of JavaScript (shortest round trip, exponent past 1e21 and below 1e-6) */
std::string formatJsNumber(double value);

/** JSON.stringify of a value */
void writeJson(const JsonValue& value, std::string& output);
std::string toJson(const JsonValue& value);

/** JSON.stringify of a string */
void writeJsonString(std::string_view text, std::string& output);

/** Value.prototype.toString as MiniSearch's default stringifyField applies it */
std::string stringifyField(const JsonValue& value);

} // namespace minisearchturbo
