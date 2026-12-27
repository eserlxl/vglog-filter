#include "json/json_parser.h"
#include "test_helpers.h"
#include <iostream>
#include <string>

using namespace json;

bool test_parser_basic() {
  std::string json = R"({"key": "value", "num": 123, "bool": true, "null": null})";
  auto val = Parser::parse(json);
  
  TEST_ASSERT(val.has_value(), "Should parse valid json");
  TEST_ASSERT(val->isObject(), "Root is object");
  
  const auto& obj = val->objectVal;
  TEST_ASSERT(obj.count("key"), "Has key");
  TEST_ASSERT(obj.at("key").stringVal == "value", "String value");
  
  TEST_ASSERT(obj.at("num").type == Value::Type::Number, "Number type");
  TEST_ASSERT(obj.at("num").numberVal == 123, "Number value");
  
  TEST_ASSERT(obj.at("bool").type == Value::Type::Boolean, "Boolean type");
  TEST_ASSERT(obj.at("bool").boolVal == true, "Boolean value");
  
  TEST_ASSERT(obj.at("null").type == Value::Type::Null, "Null type");
  
  TEST_PASS("Basic JSON parsing");
  return true;
}

bool test_parser_nested() {
  std::string json = R"({
      "nested": {
          "deep": [1, 2, "three"]
      }
  })";
  auto val = Parser::parse(json);
  TEST_ASSERT(val.has_value(), "Should parse nested");
  
  const auto& obj = val->objectVal;
  TEST_ASSERT(obj.count("nested"), "Has nested");
  const auto& nested = obj.at("nested").objectVal;
  TEST_ASSERT(nested.count("deep"), "Has deep");
  const auto& arr = nested.at("deep").arrayVal;
  TEST_ASSERT(arr.size() == 3, "Array size 3");
  TEST_ASSERT(arr[0].numberVal == 1, "Elem 1");
  TEST_ASSERT(arr[1].numberVal == 2, "Elem 2");
  TEST_ASSERT(arr[2].stringVal == "three", "Elem 3");
  
  TEST_PASS("Nested JSON parsing");
  return true;
}

bool test_parser_escapes() {
  std::string json = R"({ "str" : "a\"b\\c\/d\be\ff\ng\rh\ti" , "n" : 1 })";
  auto val = Parser::parse(json);
  TEST_ASSERT(val.has_value(), "Should parse escapes");
  
  std::string expected = "a\"b\\c/d\be\ff\ng\rh\ti";
  TEST_ASSERT(val->objectVal.at("str").stringVal == expected, "Escapes decoded");
  
  TEST_PASS("Escape sequences");
  return true;
}

bool test_parser_unicode() {
  auto val = Parser::parse(R"({"Invalid\u0020read":"\u00e9\u20AC\uD83D\uDE00\u0000"})");
  TEST_ASSERT(val.has_value(), "Should parse Unicode escapes");
  TEST_ASSERT(val->objectVal.count("Invalid read"), "Unicode escape decoded in key");
  const std::string expected = "\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80";
  TEST_ASSERT(val->objectVal.at("Invalid read").stringVal == expected + '\0',
              "Unicode escapes decoded in value");

  auto pair = Parser::parse(R"("\ud800\udc00")");
  TEST_ASSERT(pair && pair->stringVal == "\xf0\x90\x80\x80", "Lowest surrogate pair");
  auto highest = Parser::parse(R"("\udbff\udfff")");
  TEST_ASSERT(highest && highest->stringVal == "\xf4\x8f\xbf\xbf", "Highest surrogate pair");
  auto lengths = Parser::parse(R"("\u007f\u0080\u07ff\u0800\uffff")");
  TEST_ASSERT(lengths && lengths->stringVal == "\x7f\xc2\x80\xdf\xbf\xe0\xa0\x80\xef\xbf\xbf",
              "First and last code points of every length");
  auto raw = Parser::parse("\"\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\"");
  TEST_ASSERT(raw && raw->stringVal == expected, "Raw UTF-8 is preserved");
  TEST_PASS("Unicode strings");
  return true;
}

bool test_parser_malformed_json() {
  size_t pos = 0;
  TEST_ASSERT(!Parser::parse(R"("\u123")"), "Reject short Unicode escape");
  TEST_ASSERT(!Parser::parse(R"("\u12g4")"), "Reject non-hex Unicode escape");
  TEST_ASSERT(!Parser::parse(R"("\ud800")"), "Reject lone high surrogate");
  TEST_ASSERT(!Parser::parse(R"("\udc00")"), "Reject lowest low surrogate");
  TEST_ASSERT(!Parser::parse(R"({"jobs"=2})", &pos) && pos == 7, "Reject missing colon at '='");
  TEST_ASSERT(!Parser::parse(R"("\udfff")"), "Reject lone low surrogate");
  TEST_ASSERT(!Parser::parse(R"("\ud800\u0041")"), "Reject invalid surrogate pair");
  TEST_ASSERT(!Parser::parse(R"("\q")", &pos) && pos == 2, "Reject unknown escape at 'q'");
  TEST_ASSERT(!Parser::parse("\"line\nbreak\"", &pos) && pos == 5, "Reject unescaped newline");
  TEST_ASSERT(!Parser::parse("\"\xe9\"", &pos) && pos == 1, "Reject invalid raw UTF-8");
  TEST_ASSERT(!Parser::parse(R"({key":1})"), "Reject missing opening quote for key");
  TEST_ASSERT(!Parser::parse(R"({"key":1, })"), "Reject trailing object comma");
  TEST_ASSERT(!Parser::parse("[1, ]"), "Reject trailing array comma");
  TEST_ASSERT(!Parser::parse("{} []", &pos) && pos == 3, "Reject trailing value at '['");
  TEST_ASSERT(!Parser::parse("\v{}"), "Reject vertical tab as whitespace");
  TEST_ASSERT(!Parser::parse("{}\f"), "Reject form feed as whitespace");
  for (const std::string_view text : {"{}", "[]", "\"a\"", "{\"a\":1}", "[1]"}) {
    const auto truncated = text.substr(0, text.size() - 1);
    TEST_ASSERT(!Parser::parse(truncated, &pos) && pos == truncated.size(), "Reject premature EOF in " << text);
  }
  TEST_ASSERT(!Parser::parse("01"), "Reject leading zero");
  TEST_ASSERT(!Parser::parse("-01"), "Reject leading zero after minus");
  TEST_ASSERT(!Parser::parse("-"), "Reject lone minus");
  TEST_ASSERT(!Parser::parse("1.5"), "Reject fractional number");
  TEST_ASSERT(!Parser::parse("1e3", &pos) && pos == 1, "Reject exponent notation at 'e'");

  auto zero = Parser::parse(" \t\r\n-0 \t\r\n");
  TEST_ASSERT(zero && zero->type == Value::Type::Number && zero->numberVal == 0,
              "Accept negative zero surrounded by JSON whitespace");
  TEST_PASS("Malformed JSON rejection");
  return true;
}

int main() {
  bool all = true;
  all &= test_parser_basic();
  all &= test_parser_nested();
  all &= test_parser_escapes();
  all &= test_parser_unicode();
  all &= test_parser_malformed_json();
  
  if (all) {
      std::cout << "All JSON Parser Tests Passed" << std::endl;
      return 0;
  }
  return 1;
}
