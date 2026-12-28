#pragma once

#include "parsers/i_parser.h"

namespace parsers {

class ValgrindParser : public IParser {
public:
  // Behind "**PID**" Valgrind passes on messages from inside the program. Its own copies of strcpy(), operator new and
  // others tell there why they end the program. Returns such a line with "==PID==", nothing for any other line.
  [[nodiscard]] static std::optional<std::string> lastMessage(std::string_view line);

  [[nodiscard]] LineInfo inspect(std::string_view line) const override;
  [[nodiscard]] bool isBlockIntro(std::string_view lastPart, std::string_view headline) const override;
  [[nodiscard]] bool mayContinue(std::string_view lastPart) const override;
  [[nodiscard]] bool endsBefore(std::string_view line, std::string_view block, const LineInfo& info) const override;
  [[nodiscard]] LogEntry parseBlock(std::string_view rawBlock) const override;
  [[nodiscard]] std::string scrubLine(const std::string& line) const override;
  [[nodiscard]] std::string cleanRaw(const std::string& line) const override;
};

} // namespace parsers
