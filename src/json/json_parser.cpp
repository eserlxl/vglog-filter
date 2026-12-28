#include "json/json_parser.h"
#include "json_utils.h"
#include <charconv>
#include <cstdint>
#include <stdexcept>

namespace json {

namespace {

bool isDigit(char c) {
  return c >= '0' && c <= '9';
}

struct JsonParserImpl {
  static constexpr size_t MAX_NESTING_DEPTH = 64;

  std::string_view input;
  size_t pos = 0;

  void skipWhitespace() {
    while (pos < input.size()) {
      char c = input[pos];
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
      pos++;
    }
  }

  bool consume(char c) {
    skipWhitespace();
    if (pos >= input.size() || input[pos] != c) return false;
    pos++;
    return true;
  }

  std::optional<Value> parseValue(size_t depth) {
    skipWhitespace();
    if (pos >= input.size()) return std::nullopt;

    char c = input[pos];
    if (c == '{' || c == '[') {
      if (depth >= MAX_NESTING_DEPTH) return std::nullopt;
      return parseContainer(depth + 1);
    }
    if (c == '"') return parseString();
    if (c == 't') return parseLiteral("true", Value::Type::Boolean);
    if (c == 'f') return parseLiteral("false", Value::Type::Boolean);
    if (c == 'n') return parseLiteral("null", Value::Type::Null);
    if (c == '-' || isDigit(c)) return parseNumber();

    return std::nullopt;
  }

  std::optional<Value> parseContainer(size_t depth) {
    const bool object = input[pos++] == '{';
    const char close = object ? '}' : ']';
    Value val;
    val.type = object ? Value::Type::Object : Value::Type::Array;
    if (consume(close)) return val;

    do {
      std::optional<Value> key;
      if (object) {
        key = parseString();
        if (!key || !consume(':')) return std::nullopt;
        if (val.objectVal.contains(key->stringVal))
          throw std::runtime_error("JSON key " + key->stringVal + " is given twice");
      }

      auto item = parseValue(depth);
      if (!item) return std::nullopt;
      if (key) val.objectVal[std::move(key->stringVal)] = std::move(*item);
      else val.arrayVal.push_back(std::move(*item));
    } while (consume(','));

    if (!consume(close)) return std::nullopt;
    return val;
  }

  std::optional<uint32_t> parseHexCodeUnit() {
    if (input.size() - pos < 4) return std::nullopt;
    const char* start = input.data() + pos;
    const char* end = start + 4;
    uint32_t value = 0;
    auto result = std::from_chars(start, end, value, 16);
    if (result.ec != std::errc() || result.ptr != end) return std::nullopt;
    pos += 4;
    return value;
  }

  bool appendUnicodeEscape(std::string& out) {
    auto first = parseHexCodeUnit();
    if (!first) return false;

    uint32_t codePoint = *first;
    if (codePoint >= 0xd800 && codePoint <= 0xdbff) {
      if (!input.substr(pos).starts_with("\\u")) return false;
      pos += 2;
      auto second = parseHexCodeUnit();
      if (!second || *second < 0xdc00 || *second > 0xdfff) return false;
      codePoint = 0x10000 + ((codePoint - 0xd800) << 10) + (*second - 0xdc00);
    } else if (codePoint >= 0xdc00 && codePoint <= 0xdfff) {
      return false;
    }

    if (codePoint < 0x80) {
      out += static_cast<char>(codePoint);
    } else if (codePoint < 0x800) {
      out += static_cast<char>(0xc0 | (codePoint >> 6));
      out += static_cast<char>(0x80 | (codePoint & 0x3f));
    } else if (codePoint < 0x10000) {
      out += static_cast<char>(0xe0 | (codePoint >> 12));
      out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f));
      out += static_cast<char>(0x80 | (codePoint & 0x3f));
    } else {
      out += static_cast<char>(0xf0 | (codePoint >> 18));
      out += static_cast<char>(0x80 | ((codePoint >> 12) & 0x3f));
      out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f));
      out += static_cast<char>(0x80 | (codePoint & 0x3f));
    }
    return true;
  }

  std::optional<Value> parseString() {
    if (!consume('"')) return std::nullopt;
    Value val;
    val.type = Value::Type::String;

    auto& out = val.stringVal;
    while (pos < input.size()) {
      auto byte = static_cast<unsigned char>(input[pos]);
      if (byte < 0x20) return std::nullopt;
      if (byte >= 0x80) {
        auto length = json_utils::detail::utf8_multibyte_length(input.substr(pos));
        if (length == 0) return std::nullopt;
        out.append(input.substr(pos, length));
        pos += length;
        continue;
      }
      char c = input[pos++];
      if (c == '"') return val;
      if (c == '\\') {
        if (pos >= input.size()) return std::nullopt;
        switch (input[pos++]) {
          case '"': out += '"'; break;
          case '\\': out += '\\'; break;
          case '/': out += '/'; break;
          case 'b': out += '\b'; break;
          case 'f': out += '\f'; break;
          case 'n': out += '\n'; break;
          case 'r': out += '\r'; break;
          case 't': out += '\t'; break;
          case 'u':
            if (!appendUnicodeEscape(out)) return std::nullopt;
            break;
          default: --pos; return std::nullopt;
        }
      } else {
        out += c;
      }
    }
    return std::nullopt;
  }

  std::optional<Value> parseNumber() {
    size_t start = pos;
    if (input[pos] == '-') pos++;
    if (pos >= input.size() || !isDigit(input[pos])) return std::nullopt;
    if (input[pos] == '0' && pos + 1 < input.size() && isDigit(input[pos + 1])) {
      return std::nullopt;
    }

    // shortcut: integers only, extend when a setting needs a fraction
    long valLong = 0;
    auto res = std::from_chars(input.data() + start, input.data() + input.size(), valLong);
    if (res.ec != std::errc()) return std::nullopt;
    pos = static_cast<size_t>(res.ptr - input.data());

    Value val;
    val.type = Value::Type::Number;
    val.numberVal = valLong;
    return val;
  }

  std::optional<Value> parseLiteral(std::string_view spelling, Value::Type type) {
    if (!input.substr(pos).starts_with(spelling)) return std::nullopt;
    pos += spelling.size();
    Value val;
    val.type = type;
    val.boolVal = spelling == "true";
    return val;
  }
};

} // namespace

std::optional<Value> Parser::parse(std::string_view input, std::size_t* errorOffset) {
  JsonParserImpl parser{input};
  if (auto value = parser.parseValue(0)) {
    parser.skipWhitespace();
    if (parser.pos == input.size()) return value;
  }
  if (errorOffset) *errorOffset = parser.pos;
  return std::nullopt;
}

} // namespace json
