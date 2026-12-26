#include "log_parser.h"
#include <algorithm>
#include <cctype>
#include <charconv>

namespace {
constexpr bool is_digit(char c) noexcept {
  return c >= '0' && c <= '9';
}

bool isFrameLocation(std::string_view loc) noexcept {
  if (loc.starts_with("in "))
    return true;
  const size_t colon = loc.rfind(':');
  if (colon == std::string_view::npos || colon + 1 == loc.size())
    return false;
  for (char c : loc.substr(colon + 1)) {
    if (!is_digit(c))
      return false;
  }
  return true;
}
} // namespace

std::optional<LogParser::HeaderResult> LogParser::parseHeader(std::string_view line) {
  // Relaxed check: a line without the prefix is just content
  const auto prefix = splitPrefix(line);
  std::string_view content_view = prefix ? prefix->content : line;
  const int32_t pid = prefix ? prefix->pid : 0;

  // Trim leading whitespace
  while (!content_view.empty() && std::isspace(static_cast<unsigned char>(content_view.front()))) {
    content_view.remove_prefix(1);
  }

  if (content_view.empty())
    return std::nullopt;

  // Check for Timestamp (e.g., "00:00:00.123 ")
  // Format is usually HH:MM:SS.ms or just HH:MM:SS
  std::optional<std::string> timestamp;
  if (prefix && !prefix->timestamp.empty()) {
    timestamp = std::string(prefix->timestamp);
  } else if (content_view.size() >= 8 && is_digit(content_view[0]) && is_digit(content_view[1]) &&
      content_view[2] == ':' && is_digit(content_view[3])) {
    // Simple heuristic: if it looks like time, take it.
    // Scan until space
    size_t pos = 0;
    while (pos < content_view.size() &&
           !std::isspace(static_cast<unsigned char>(content_view[pos]))) {
      pos++;
    }
    timestamp = std::string(content_view.substr(0, pos));
    // Remove timestamp and following space from content
    content_view.remove_prefix(pos);
    while (!content_view.empty() &&
           std::isspace(static_cast<unsigned char>(content_view.front()))) {
      content_view.remove_prefix(1);
    }
  }

  while (!content_view.empty() && std::isspace(static_cast<unsigned char>(content_view.back()))) {
    content_view.remove_suffix(1);
  }

  // Check for Thread ID (e.g., "Thread 2: ...")
  std::optional<int32_t> tid;
  std::string_view error_part = content_view;

  if (content_view.starts_with("Thread ")) {
    size_t pos = 7; // "Thread " length
    size_t num_start = pos;
    while (pos < content_view.size() && is_digit(content_view[pos])) {
      pos++;
    }
    if (pos > num_start && pos < content_view.size()) {
      const bool named = content_view[pos] == ' ' && content_view.ends_with(':'); // "Thread 2 NAME:"
      const size_t colon = named ? content_view.size() - 1 : pos;
      int32_t thread = 0;
      if (content_view[colon] == ':' &&
          std::from_chars(content_view.data() + num_start, content_view.data() + pos, thread).ec ==
              std::errc{}) {
        tid = thread;
        error_part = content_view.substr(colon + 1);
        if (error_part.starts_with(' '))
          error_part.remove_prefix(1);
      }
    }
  }

  return HeaderResult{pid, std::string(error_part), tid, std::move(timestamp)};
}

std::optional<LogEntry::StackFrame> LogParser::parseFrameStructured(std::string_view line) {
  auto content = removePrefix(line);
  if (content.empty())
    return std::nullopt;

  size_t start = 0;
  while (start < content.size() && std::isspace(static_cast<unsigned char>(content[start])))
    start++;

  std::string_view trimmed = content.substr(start);
  bool has_prefix = false;

  // Without the address "at (basic_string.h:1435)" is the inlined function at().
  if (trimmed.starts_with("at 0x") || trimmed.starts_with("by 0x")) {
    trimmed.remove_prefix(3);
    has_prefix = true;
  }

  // Parse address ONLY if has_prefix is true (standard format)
  // If scrubbed, it might just be "func (loc)"

  std::string address;
  std::string_view rest = trimmed;

  if (has_prefix) {
    size_t colon = trimmed.find(':');
    if (colon != std::string_view::npos) {
      address = std::string(trimmed.substr(0, colon));
      size_t func_start = colon + 1;
      while (func_start < trimmed.size() &&
             std::isspace(static_cast<unsigned char>(trimmed[func_start])))
        func_start++;
      rest = trimmed.substr(func_start);
    }
  }

  // The path itself can contain parentheses.
  const size_t last_paren_close = rest.find_last_not_of(" \t\r\n");
  size_t last_paren_open = std::string_view::npos;
  if (last_paren_close != std::string_view::npos && rest[last_paren_close] == ')') {
    size_t depth = 1;
    for (size_t i = last_paren_close; i > 0; --i) {
      if (rest[i - 1] == ')')
        ++depth;
      else if (rest[i - 1] == '(' && --depth == 0) {
        last_paren_open = i - 1;
        break;
      }
    }
  }

  std::string function;
  std::string location;

  if (last_paren_open != std::string_view::npos) {
    std::string_view loc_view =
        rest.substr(last_paren_open + 1, last_paren_close - last_paren_open - 1);
    if (!has_prefix && !isFrameLocation(loc_view)) {
      return std::nullopt;
    }

    function = std::string(rest.substr(0, last_paren_open));
    while (!function.empty() && std::isspace(static_cast<unsigned char>(function.back())))
      function.pop_back();

    location = std::string(loc_view);
  } else {
    if (has_prefix || rest == "???") {
      // If we had a prefix but no parens, or a scrubbed nameless frame, treat rest as function
      function = std::string(rest);
    } else {
      // If no prefix and no parens, it's just raw text, not a frame
      return std::nullopt;
    }
  }

  return LogEntry::StackFrame{std::string(content), std::move(address), std::move(function),
                              std::move(location)};
}

std::optional<std::string> LogParser::parseStackFrame(std::string_view line) {
  // Expected: "   at 0x..." or "   by 0x..."
  // But processed line might have prefix removed already.
  // Let's assume input is full line.

  auto content = removePrefix(line);
  if (content.find("at : ") != std::string_view::npos ||
      content.find("by : ") != std::string_view::npos ||
      content.find("at 0x") != std::string_view::npos ||
      content.find("by 0x") != std::string_view::npos) {

    return std::string(content);
  }

  return std::nullopt;
}

std::optional<LogParser::Prefix> LogParser::splitPrefix(std::string_view line) {
  if (!line.starts_with("=="))
    return std::nullopt;
  line.remove_prefix(2);

  Prefix prefix;
  size_t timeEnd = 0;
  bool hasColon = false;
  for (; timeEnd < line.size() && (is_digit(line[timeEnd]) || line[timeEnd] == ':' || line[timeEnd] == '.'); ++timeEnd)
    hasColon |= line[timeEnd] == ':';
  if (hasColon && timeEnd < line.size() && line[timeEnd] == ' ') {
    prefix.timestamp = line.substr(0, timeEnd);
    line.remove_prefix(timeEnd + 1);
  }

  const auto [end, err] = std::from_chars(line.data(), line.data() + line.size(), prefix.pid);
  if (err == std::errc::invalid_argument || !is_digit(line.front()))
    return std::nullopt;
  line.remove_prefix(static_cast<size_t>(end - line.data()));
  if (!line.starts_with("=="))
    return std::nullopt;
  line.remove_prefix(2);
  const auto contentSize = line.size();
  while (!line.empty() && (line.front() == ' ' || (line.front() >= '\t' && line.front() <= '\r')))
    line.remove_prefix(1);
  prefix.content = line;
  prefix.indent = contentSize - line.size();
  return prefix;
}

std::string_view LogParser::removePrefix(std::string_view line) {
  const auto prefix = splitPrefix(line);
  return prefix ? prefix->content : line;
}
