#pragma once

#include "log_entry.h"
#include <string>
#include <string_view>

namespace parsers {

/// Takes the first line off the block, without its '\n'.
constexpr std::string_view takeLine(std::string_view& block) {
  const auto line = block.substr(0, block.find('\n'));
  block.remove_prefix(line.size());
  if (!block.empty()) block.remove_prefix(1);
  return line;
}

/**
 * @brief Interface for sanitizer-specific log parsing strategies.
 */
class IParser {
public:
  virtual ~IParser() = default;

  /**
   * @brief Determines if the line marks the start of a new error block.
   */
  [[nodiscard]] virtual bool isBlockStart(std::string_view line) const = 0;

  /**
   * @brief Determines if a block only leads to this headline.
   * @param lastPart The block from its last headline on.
   */
  [[nodiscard]] virtual bool isBlockIntro(std::string_view /*lastPart*/, std::string_view /*headline*/) const {
    return false;
  }

  /**
   * @brief Determines if the block ends with this line, which is part of it only when isRelevant() says so.
   */
  [[nodiscard]] virtual bool isBlockEnd(std::string_view) const { return false; }

  /**
   * @brief Determines if a block goes on below an empty line.
   * @param lastPart The block from its last headline on.
   */
  [[nodiscard]] virtual bool mayContinue(std::string_view /*lastPart*/) const { return false; }

  /**
   * @brief Determines if the line stands outside the open block and so ends it.
   */
  [[nodiscard]] virtual bool endsBefore(std::string_view /*line*/, std::string_view /*block*/) const { return false; }

  /**
   * @brief Determines if the line is relevant to this sanitizer (should be buffered).
   */
  [[nodiscard]] virtual bool isRelevant(std::string_view line) const = 0;

  /**
   * @brief Parses a complete raw block into a structured entry.
   */
  [[nodiscard]] virtual LogEntry parseBlock(std::string_view rawBlock) const = 0;

  /**
   * @brief Cleans a line for signature generation (canonicalization).
   */
  [[nodiscard]] virtual std::string scrubLine(const std::string& line) const = 0;

  /**
   * @brief Cleans a line for raw validation/storage (e.g. removing pointers).
   */
  [[nodiscard]] virtual std::string cleanRaw(const std::string& line) const = 0;

  /**
   * @brief Extracts PID from a single line if present.
   */

  [[nodiscard]] virtual std::optional<int32_t> extractPid(std::string_view line) const = 0;

  /**
   * @brief Extracts the thread ID from a standalone thread announcement.
   */
  [[nodiscard]] virtual std::optional<int32_t> extractTid(std::string_view) const {
    return std::nullopt;
  }
};


} // namespace parsers
