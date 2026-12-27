#pragma once

#include "parsers/i_parser.h"

namespace parsers {

class ValgrindParser : public IParser {
public:
  [[nodiscard]] bool isBlockStart(std::string_view line) const override;
  [[nodiscard]] bool isBlockIntro(std::string_view lastPart, std::string_view headline) const override;
  [[nodiscard]] bool isBlockEnd(std::string_view line) const override;
  [[nodiscard]] bool mayContinue(std::string_view lastPart) const override;
  [[nodiscard]] bool endsBefore(std::string_view line, std::string_view block) const override;
  [[nodiscard]] bool isRelevant(std::string_view line) const override;
  [[nodiscard]] LogEntry parseBlock(std::string_view rawBlock) const override;
  [[nodiscard]] std::string scrubLine(const std::string& line) const override;
  [[nodiscard]] std::string cleanRaw(const std::string& line) const override;
  [[nodiscard]] std::optional<int32_t> extractPid(std::string_view line) const override;
  [[nodiscard]] std::optional<int32_t> extractTid(std::string_view line) const override;
};

} // namespace parsers
