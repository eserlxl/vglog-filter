#pragma once

#include "json_utils.h"
#include <concepts>
#include <string>
#include <string_view>

namespace json {

class Builder {
public:
  /// A text, a whole number or a bool; nothing else compiles.
  Builder& add(std::string_view key, const auto& value) {
    writeKey(key);
    return write(value);
  }
  
  Builder& startObject(std::string_view key); // Start named object
  Builder& startObject(); // Start anonymous object (for arrays)
  Builder& endObject();
  
  Builder& startArray(std::string_view key);
  
  Builder& addElement(const auto& value) {
    ensureComma();
    return write(value);
  }

  Builder& endArray();

  std::string str() const;

private:
  void ensureComma();
  void writeKey(std::string_view key);
  Builder& write(std::string_view text);
  Builder& write(std::integral auto value) {
    if constexpr (std::same_as<decltype(value), bool>) buffer += value ? "true" : "false";
    else buffer += std::to_string(value);
    return *this;
  }

  std::string buffer = "{";
};

} // namespace json
