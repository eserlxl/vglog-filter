#pragma once

#include "log_entry.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

class LogParser {
public:
  struct HeaderResult {
    int32_t pid;
    std::string errorType;
    std::optional<int32_t> tid;
    std::optional<std::string> timestamp;
  };

  /**
   * @brief Parses a header line to extract PID, Error Type, and optional Thread ID.
   *
   * @param line The line to parse (e.g. "==12345== Thread 2: Invalid read...")
   * @return HeaderResult if successful, or std::nullopt.
   */
  [[nodiscard]] static std::optional<HeaderResult> parseHeader(std::string_view line);

  /**
   * @brief Parses a stack frame line into components.
   * @return LogEntry::StackFrame if valid, or std::nullopt.
   */
  [[nodiscard]] static std::optional<LogEntry::StackFrame> parseFrameStructured(
      std::string_view line);

  /**
   * @brief Parses a stack frame line.
   *
   * @param line The line to parse (e.g. "   at 0x4C2...: malloc (vg_replace_malloc.c:299)")
   * @return The cleaned stack frame content if it matches known patterns.
   */
  [[nodiscard]] static std::optional<std::string> parseStackFrame(std::string_view line);

  /**
   * @brief Helper to remove the Valgrind prefix "==12345== ".
   */
  struct Prefix {
    int32_t pid = 0;
    std::string_view timestamp; // empty unless valgrind ran with --time-stamp=yes
    std::string_view content;   // rest of the line, without leading spaces
    std::size_t indent = 0;
  };
  // Splits "==PID== text" and "==DD:HH:MM:SS.mmm PID== text"; nullopt for any other line.
  [[nodiscard]] static std::optional<Prefix> splitPrefix(std::string_view line);

  [[nodiscard]] static std::string_view removePrefix(std::string_view line);
};
