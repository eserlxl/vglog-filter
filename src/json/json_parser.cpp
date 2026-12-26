#include "json/json_parser.h"
#include <charconv>
#include <cstdint>

namespace json_utils::detail {
std::size_t utf8_multibyte_length(std::string_view text);
}

namespace json {

namespace {

bool isDigit(char c) {
  return c >= '0' && c <= '9';
}

class JsonParserImpl {
public:
  explicit JsonParserImpl(std::string_view in) : input(in), pos(0) {}

  std::optional<Value> parse() {
    auto value = parseValue(0);
    if (!value) return std::nullopt;
    skipWhitespace();
    if (pos != input.size()) return std::nullopt;
    return value;
  }

private:
  static constexpr size_t MAX_NESTING_DEPTH = 64;

  std::string_view input;
  size_t pos;

  void skipWhitespace() {
    while (pos < input.size()) {
      char c = input[pos];
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
      pos++;
    }
  }

  std::optional<Value> parseValue(size_t depth) {
    skipWhitespace();
    if (pos >= input.size()) return std::nullopt;

    char c = input[pos];
    if (c == '{' || c == '[') {
      if (depth >= MAX_NESTING_DEPTH) return std::nullopt;
      return c == '{' ? parseObject(depth + 1) : parseArray(depth + 1);
    }
    if (c == '"') return parseString();
    if (c == 't') return parseTrue();
    if (c == 'f') return parseFalse();
    if (c == 'n') return parseNull();
    if (c == '-' || isDigit(c)) return parseNumber();

    return std::nullopt;
  }

  std::optional<Value> parseObject(size_t depth) {
    Value val;
    val.type = Value::Type::Object;
    pos++; // skip '{'

    skipWhitespace();
    if (pos < input.size() && input[pos] == '}') {
      pos++;
      return val;
    }

    while (true) {
      auto keyVal = parseString();
      if (!keyVal) return std::nullopt;
      std::string key = keyVal->stringVal;

      skipWhitespace();
      if (pos >= input.size() || input[pos] != ':') return std::nullopt;
      pos++; // skip ':'

      auto memberVal = parseValue(depth);
      if (!memberVal) return std::nullopt;

      val.objectVal[key] = std::move(*memberVal);

      skipWhitespace();
      if (pos >= input.size()) return std::nullopt;
      if (input[pos] == '}') {
        pos++;
        return val;
      }
      if (input[pos] != ',') return std::nullopt;
      pos++;
      skipWhitespace();
    }
  }

  std::optional<Value> parseArray(size_t depth) {
    Value val;
    val.type = Value::Type::Array;
    pos++; // skip '['

    skipWhitespace();
    if (pos < input.size() && input[pos] == ']') {
      pos++;
      return val;
    }

    while (true) {
      auto elem = parseValue(depth);
      if (!elem) return std::nullopt;
      val.arrayVal.push_back(std::move(*elem));

      skipWhitespace();
      if (pos >= input.size()) return std::nullopt;
      if (input[pos] == ']') {
        pos++;
        return val;
      }
      if (input[pos] != ',') return std::nullopt;
      pos++;
    }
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
    if (pos >= input.size() || input[pos] != '"') return std::nullopt;
    Value val;
    val.type = Value::Type::String;
    pos++; // skip '"'

    auto& out = val.stringVal;
    while (pos < input.size()) {
      char c = input[pos++];
      auto byte = static_cast<unsigned char>(c);
      if (c == '"') return val;
      if (byte < 0x20) return std::nullopt;
      if (byte >= 0x80) {
        auto length = json_utils::detail::utf8_multibyte_length(input.substr(pos - 1));
        if (length == 0) return std::nullopt;
        out.append(input.substr(pos - 1, length));
        pos += length - 1;
        continue;
      }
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
          default: return std::nullopt;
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

  std::optional<Value> parseTrue() {
    if (input.substr(pos).starts_with("true")) {
      pos += 4;
      Value val;
      val.type = Value::Type::Boolean;
      val.boolVal = true;
      return val;
    }
    return std::nullopt;
  }

  std::optional<Value> parseFalse() {
    if (input.substr(pos).starts_with("false")) {
      pos += 5;
      Value val;
      val.type = Value::Type::Boolean;
      val.boolVal = false;
      return val;
    }
    return std::nullopt;
  }

  std::optional<Value> parseNull() {
    if (input.substr(pos).starts_with("null")) {
      pos += 4;
      Value val;
      val.type = Value::Type::Null;
      return val;
    }
    return std::nullopt;
  }
};

} // namespace

std::optional<Value> Parser::parse(std::string_view input) {
  JsonParserImpl impl(input);
  return impl.parse();
}

} // namespace json
