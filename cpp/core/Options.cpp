#include "Options.h"

#include <cctype>
#include <cmath>
#include <stdexcept>

namespace minisearchturbo {

namespace {

[[noreturn]] void invalid(const std::string& message) {
  throw std::invalid_argument("MiniSearch: " + message);
}

std::vector<std::string> readStringList(const JsonValue& json, const char* name) {
  if (!json.isArray()) {
    invalid(std::string("\"") + name + "\" must be an array of strings");
  }
  std::vector<std::string> list;
  list.reserve(json.items().size());
  for (const auto& item : json.items()) {
    if (!item.isString()) {
      invalid(std::string("\"") + name + "\" must be an array of strings");
    }
    list.push_back(item.asString());
  }
  return list;
}

double readNumber(const JsonValue& json, const char* name) {
  if (!json.isNumber() || !std::isfinite(json.asNumber())) {
    invalid(std::string("\"") + name + "\" must be a finite number");
  }
  return json.asNumber();
}

std::string lowercase(std::string text) {
  for (char& character : text) {
    character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
  }
  return text;
}

FilterClause readFilterClause(const JsonValue& json) {
  if (!json.isObject()) {
    invalid("a filter clause must be an object");
  }
  FilterClause clause;
  const JsonValue* field = json.find("field");
  if (field == nullptr || !field->isString()) {
    invalid("a filter clause needs a \"field\"");
  }
  clause.field = field->asString();
  if (const JsonValue* in = json.find("in")) {
    clause.in = readStringList(*in, "in");
  }
  if (const JsonValue* prefix = json.find("prefix")) {
    clause.prefixes = readStringList(*prefix, "prefix");
  }
  return clause;
}

} // namespace

IndexOptions IndexOptions::fromJson(const JsonValue& json) {
  if (!json.isObject()) {
    invalid("options must be an object");
  }
  IndexOptions options;
  const JsonValue* fields = json.find("fields");
  if (fields == nullptr || fields->isNull()) {
    invalid("option \"fields\" must be provided");
  }
  options.fields = readStringList(*fields, "fields");
  for (size_t i = 0; i < options.fields.size(); ++i) {
    for (size_t j = 0; j < i; ++j) {
      if (options.fields[i] == options.fields[j]) {
        invalid("field \"" + options.fields[i] + "\" is listed twice");
      }
    }
  }
  if (options.fields.size() > 0xFFFF) {
    invalid("too many fields");
  }
  if (const JsonValue* idField = json.find("idField"); idField != nullptr && !idField->isNull()) {
    if (!idField->isString()) {
      invalid("\"idField\" must be a string");
    }
    options.idField = idField->asString();
  }
  if (const JsonValue* storeFields = json.find("storeFields"); storeFields != nullptr && !storeFields->isNull()) {
    options.storeFields = readStringList(*storeFields, "storeFields");
  }
  if (const JsonValue* processTerm = json.find("processTerm"); processTerm != nullptr && !processTerm->isNull()) {
    if (!processTerm->isString()) {
      invalid("\"processTerm\" must be the name of a native term processor");
    }
    options.processTerm = parseTermProcessor(processTerm->asString());
  }
  if (const JsonValue* searchOptions = json.find("searchOptions");
      searchOptions != nullptr && searchOptions->isObject()) {
    options.searchOptions = *searchOptions;
    // Checked now rather than at the first search
    SearchOptions check;
    check.merge(*searchOptions);
  }
  return options;
}

void SearchOptions::merge(const JsonValue& json) {
  if (!json.isObject()) {
    return;
  }
  for (const auto& [key, value] : json.members()) {
    if (key == "fields") {
      if (value.isNull()) {
        fields.reset();
      } else {
        fields = readStringList(value, "fields");
      }
    } else if (key == "boost") {
      if (!value.isObject()) {
        invalid("\"boost\" must be an object");
      }
      boost.clear();
      for (const auto& [field, factor] : value.members()) {
        boost.emplace_back(field, readNumber(factor, "boost"));
      }
    } else if (key == "prefix") {
      if (value.isBool()) {
        prefix = value.asBool() ? PrefixMode::All : PrefixMode::None;
      } else if (value.isString() && value.asString() == "last") {
        prefix = PrefixMode::Last;
      } else if (value.isNull()) {
        prefix = PrefixMode::None;
      } else {
        invalid("\"prefix\" must be a boolean or \"last\"");
      }
    } else if (key == "fuzzy") {
      if (value.isBool()) {
        fuzzy = value.asBool() ? 0.2 : 0;
      } else if (value.isNull()) {
        fuzzy = 0;
      } else {
        fuzzy = readNumber(value, "fuzzy");
        if (fuzzy < 0) {
          invalid("\"fuzzy\" cannot be negative");
        }
      }
    } else if (key == "fuzzyMinLength") {
      fuzzyMinLength = static_cast<uint32_t>(std::max(0.0, readNumber(value, "fuzzyMinLength")));
    } else if (key == "maxFuzzy") {
      maxFuzzy = readNumber(value, "maxFuzzy");
    } else if (key == "weights") {
      if (!value.isObject()) {
        invalid("\"weights\" must be an object");
      }
      if (const JsonValue* weight = value.find("fuzzy")) {
        fuzzyWeight = readNumber(*weight, "weights.fuzzy");
      }
      if (const JsonValue* weight = value.find("prefix")) {
        prefixWeight = readNumber(*weight, "weights.prefix");
      }
    } else if (key == "combineWith") {
      if (!value.isString()) {
        invalid("\"combineWith\" must be a string");
      }
      const std::string operation = lowercase(value.asString());
      if (operation == "or") {
        combineWith = Combination::Or;
      } else if (operation == "and") {
        combineWith = Combination::And;
      } else if (operation == "and_not") {
        combineWith = Combination::AndNot;
      } else {
        invalid("Invalid combination operator: " + value.asString());
      }
    } else if (key == "bm25") {
      if (!value.isObject()) {
        invalid("\"bm25\" must be an object");
      }
      if (const JsonValue* k = value.find("k")) {
        bm25.k = readNumber(*k, "bm25.k");
      }
      if (const JsonValue* b = value.find("b")) {
        bm25.b = readNumber(*b, "bm25.b");
      }
      if (const JsonValue* d = value.find("d")) {
        bm25.d = readNumber(*d, "bm25.d");
      }
    } else if (key == "filter") {
      filter.clear();
      if (value.isNull()) {
        continue;
      }
      if (value.isArray()) {
        for (const auto& clause : value.items()) {
          filter.push_back(readFilterClause(clause));
        }
      } else {
        filter.push_back(readFilterClause(value));
      }
    } else if (key == "limit") {
      if (value.isNull()) {
        limit = 0;
      } else {
        const double requested = readNumber(value, "limit");
        limit = requested <= 0 ? 0 : static_cast<uint32_t>(std::min(requested, 4294967295.0));
      }
    }
    // Other keys (queries, callbacks handled in JavaScript) are not search options of the engine
  }
}

} // namespace minisearchturbo
