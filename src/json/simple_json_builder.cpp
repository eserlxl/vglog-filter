#include "json/simple_json_builder.h"

namespace json {

void Builder::ensureComma() {
  // No complete JSON value ends in '{' or '['.
  if (buffer.back() != '{' && buffer.back() != '[') buffer += ',';
}

void Builder::writeKey(std::string_view key) {
  ensureComma();
  write(key);
  buffer += ':';
}

Builder& Builder::write(std::string_view text) {
  buffer += '"';
  buffer += json_utils::escape_string(text);
  buffer += '"';
  return *this;
}

Builder& Builder::startObject(std::string_view key) {
  writeKey(key);
  buffer += "{";
  return *this;
}

Builder& Builder::startObject() {
  ensureComma();
  buffer += "{";
  return *this;
}

Builder& Builder::endObject() {
  buffer += "}";
  return *this;
}

Builder& Builder::startArray(std::string_view key) {
  writeKey(key);
  buffer += "[";
  return *this;
}

Builder& Builder::endArray() {
  buffer += "]";
  return *this;
}

std::string Builder::str() const {
  return buffer + '}';
}

} // namespace json
