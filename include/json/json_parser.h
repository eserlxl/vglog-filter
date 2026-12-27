#pragma once

#include <map>
#include <string>
#include <vector>
#include <optional>

namespace json {

struct Value;

using ObjectMap = std::map<std::string, Value>;
using ArrayVec = std::vector<Value>;

struct Value {
  enum class Type { Null, Object, Array, String, Number, Boolean };
  
  Type type = Type::Null;
  
  std::string stringVal;
  ObjectMap objectVal;
  ArrayVec arrayVal;
  long numberVal = 0;
  bool boolVal = false;
  
  bool isObject() const { return type == Type::Object; }
  bool isArray() const { return type == Type::Array; }
};

class Parser {
public:
  static std::optional<Value> parse(std::string_view input);
};

} // namespace json
