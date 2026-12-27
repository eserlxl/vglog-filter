#pragma once

#include "parsers/i_parser.h"

namespace parsers {

class AsanParser : public IParser {
public:
  [[nodiscard]] static bool isErrorHeadline(std::string_view line);
  // What a sanitizer says about itself, such as "==7==LeakSanitizer has encountered a fatal error."
  [[nodiscard]] static bool isNotice(std::string_view line);
  [[nodiscard]] LineInfo inspect(std::string_view line) const override;
  [[nodiscard]] bool endsBefore(std::string_view line, std::string_view block, const LineInfo& info) const override;
  [[nodiscard]] LogEntry parseBlock(std::string_view rawBlock) const override;
  [[nodiscard]] std::string scrubLine(const std::string& line) const override;
  [[nodiscard]] std::string cleanRaw(const std::string& line) const override;
};

} // namespace parsers
