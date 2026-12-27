#pragma once

#include "json_utils.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace json {

class Builder {
public:
  Builder& add(std::string_view key, std::string_view value);
  Builder& add(std::string_view key, const char* value); 
  Builder& add(std::string_view key, int64_t value);
  Builder& add(std::string_view key, int value); 
  Builder& add(std::string_view key, bool value);
  
  // Deleted dangerous overloads
  Builder& add(std::string_view key, std::nullptr_t) = delete;
  Builder& add(std::string_view key, float) = delete;
  Builder& add(std::string_view key, double) = delete;
  
  Builder& startObject(std::string_view key); // Start named object
  Builder& startObject(); // Start anonymous object (for arrays)
  Builder& endObject();
  
  Builder& startArray(std::string_view key);
  
  // Array elements
  Builder& addElement(std::string_view value); 
  Builder& addElement(int64_t value);

  Builder& endArray();

  std::string str() const;

private:
  void ensureComma();
  void writeKey(std::string_view key);

  std::string buffer = "{";
};

} // namespace json
