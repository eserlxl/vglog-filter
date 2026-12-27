#include "json/simple_json_builder.h"

namespace json {

void Builder::ensureComma() {
  // No complete JSON value ends in '{' or '['.
  if (buffer.back() != '{' && buffer.back() != '[') buffer += ',';
}

void Builder::writeKey(std::string_view key) {
  ensureComma();
  buffer += '"';
  buffer += json_utils::escape_string(key);
  buffer += "\":";
}

Builder& Builder::add(std::string_view key, std::string_view value) {
  writeKey(key);
  buffer += "\"";
  buffer += json_utils::escape_string(value);
  buffer += "\"";
  return *this;
}

Builder& Builder::add(std::string_view key, const char* value) {
  return add(key, std::string_view(value));
}

Builder& Builder::add(std::string_view key, int64_t value) {
  writeKey(key);
  buffer += std::to_string(value);
  return *this;
}

Builder& Builder::add(std::string_view key, int value) {
  return add(key, static_cast<int64_t>(value));
}

Builder& Builder::add(std::string_view key, bool value) {
  writeKey(key);
  buffer += (value ? "true" : "false");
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

Builder& Builder::addElement(std::string_view value) {
  ensureComma();
  buffer += "\"";
  buffer += json_utils::escape_string(value);
  buffer += "\"";
  return *this;
}

Builder& Builder::addElement(int64_t value) {
  ensureComma();
  buffer += std::to_string(value);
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
