// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Common test macros and helpers for vglog-filter tests
#pragma once
#include <canonicalization.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <json/json_parser.h>
#include <log_processor.h>
#include <memory>
#include <options.h>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <store_log_writer.h>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#define TEST_ASSERT(condition, message)                                                            \
  do {                                                                                             \
    if (!(condition)) {                                                                            \
      std::cerr << "FAIL: " << message << std::endl;                                               \
      return false;                                                                                \
    }                                                                                              \
  } while (0)

#define TEST_PASS(message)                                                                         \
  do {                                                                                             \
    std::cout << "PASS: " << message << std::endl;                                                 \
  } while (0)

namespace json {
// The parsed values are the same; the order of the members of an object does not count.
inline bool operator==(const Value& a, const Value& b) {
  return std::tie(a.type, a.stringVal, a.numberVal, a.boolVal, a.objectVal, a.arrayVal) ==
         std::tie(b.type, b.stringVal, b.numberVal, b.boolVal, b.objectVal, b.arrayVal);
}
} // namespace json

inline std::string read_file_to_string(const std::string& path) {
  std::ifstream f(path);
  if (!f) throw std::runtime_error("cannot open " + path);
  std::stringstream buffer;
  buffer << f.rdbuf();
  return buffer.str();
}

inline std::string trim(std::string_view s) {
  auto start = s.find_first_not_of(" \t\r\n");
  if (start == std::string_view::npos)
    return "";
  auto end = s.find_last_not_of(" \t\r\n");
  return std::string(s.substr(start, end - start + 1));
}

inline std::string canon(std::string_view s) {
  return canonicalization::canon(s);
}

// The entries that the program makes out of this input.
inline std::vector<LogEntry> process_log(std::string_view input, const Options& opt = {}) {
  auto writer = std::make_unique<StoreLogWriter>();
  const auto* store = writer.get();
  LogProcessor processor(opt, std::move(writer));
  std::istringstream in{std::string(input)};
  processor.processStream(in);
  return store->getEntries();
}

// Entries as one text: "thread: type" and below it "  function @ location" for every frame.
inline std::string outline(const std::vector<LogEntry>& entries) {
  std::string text;
  for (const auto& entry : entries) {
    text += std::to_string(entry.tid.value_or(0)) + ": " + entry.errorType + "\n";
    for (const auto& frame : entry.stackFrames) text += "  " + frame.function + " @ " + frame.location + "\n";
  }
  return text;
}

// An entry that uses every field, with characters that the report formats have to escape
inline LogEntry full_entry() {
  LogEntry entry;
  entry.timestamp = "12:34:56";
  entry.pid = 12345;
  entry.tid = 99;
  entry.errorType = "Error \"<T&>";
  entry.signature = "sig one\nsig two";
  entry.rawContent = "raw <T&>";
  entry.stackTrace = {"stack <T&>", "stack two <T&>"};
  entry.sourceContext = {"source <T&>", "source two <T&>"};
  entry.stackFrames = {{"frame <T&>", "0x1", "func, <T&>", "main.cpp:55"},
                       {"frame two <T&>", "0x2", "other", "other.cpp:7"}};
  return entry;
}

inline bool expect_text(std::string_view name, std::string_view actual, std::string_view expected) {
  if (actual == expected) return true;
  std::cerr << "FAIL: " << name << "\nexpected:\n" << expected << "\nactual:\n" << actual << "\n";
  return false;
}

template <typename Action> bool throws_runtime_error(Action&& action) {
  try {
    action();
  } catch (const std::runtime_error&) {
    return true;
  }
  return false;
}
