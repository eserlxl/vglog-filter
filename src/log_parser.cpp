#include "log_parser.h"
#include "canonicalization.h"
#include <algorithm>
#include <charconv>

namespace {
constexpr bool is_digit(char c) noexcept {
  return c >= '0' && c <= '9';
}

bool isFrameLocation(std::string_view loc) noexcept {
  if (loc.starts_with("in "))
    return true;
  const auto colon = loc.find_last_not_of("0123456789");
  return colon != loc.npos && loc[colon] == ':' && colon + 1 < loc.size();
}

std::optional<int32_t> takeThread(std::string_view& content) {
  constexpr std::string_view threadPrefix = "Thread ";
  // Signed from_chars would also accept "-0".
  if (content.starts_with(threadPrefix) && content.size() > threadPrefix.size() &&
      is_digit(content[threadPrefix.size()])) {
    int32_t thread = 0;
    const auto* end = content.data() + content.size();
    const auto [ptr, ec] = std::from_chars(content.data() + threadPrefix.size(), end, thread);
    const std::string_view rest(ptr, end);
    const bool named = rest.starts_with(' ') && rest.ends_with(':'); // "Thread 2 NAME:"
    if (ec == std::errc{} && (rest.starts_with(':') || named)) {
      content = named ? std::string_view{} : rest.substr(1);
      if (content.starts_with(' ')) content.remove_prefix(1);
      return thread;
    }
  }
  return std::nullopt;
}
} // namespace

std::optional<LogEntry> LogParser::parseHeader(std::string_view line) {
  // A thread heading can arrive with its Valgrind prefix already removed.
  const auto prefix = splitPrefix(line);
  auto content = canonicalization::trim_view(prefix ? prefix->content : line);
  if (content.empty())
    return std::nullopt;

  LogEntry entry;
  if (prefix) entry.pid = prefix->pid;
  if (prefix && !prefix->timestamp.empty()) {
    entry.timestamp = prefix->timestamp;
  } else if (content.size() >= 8 && is_digit(content[0]) && is_digit(content[1]) &&
             content[2] == ':' && is_digit(content[3])) {
    const auto end = std::ranges::find_if(content, canonicalization::is_space);
    entry.timestamp.emplace(content.begin(), end);
    content = canonicalization::ltrim_view({end, content.end()});
  }

  entry.tid = takeThread(content);
  entry.errorType = content;
  return entry;
}

// "Thread 2:" and "Thread 2 NAME:" stand on a line of their own above the headline.
std::optional<int32_t> LogParser::Prefix::standaloneThread() const {
  if (!content.starts_with("Thread ")) return std::nullopt;
  auto rest = canonicalization::trim_view(content);
  const auto tid = takeThread(rest);
  return rest.empty() ? tid : std::nullopt;
}

std::optional<LogEntry::StackFrame> LogParser::parseFrameStructured(std::string_view line) {
  const auto content = removePrefix(line);
  // Without the address "at (basic_string.h:1435)" is the inlined function at().
  const bool has_prefix = content.starts_with("at 0x") || content.starts_with("by 0x");
  std::string_view address;
  auto rest = content;
  if (has_prefix) {
    rest.remove_prefix(3);
    if (const auto colon = rest.find(':'); colon != rest.npos) {
      address = rest.substr(0, colon);
      rest = canonicalization::ltrim_view(rest.substr(colon + 1));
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

  // Without a location, "???" is the only recognizable scrubbed frame.
  auto function = rest;
  std::string_view location;
  if (last_paren_open != std::string_view::npos) {
    location = rest.substr(last_paren_open + 1, last_paren_close - last_paren_open - 1);
    if (!has_prefix && !isFrameLocation(location))
      return std::nullopt;
    function = canonicalization::rtrim_view_internal(rest.substr(0, last_paren_open));
  } else if (!has_prefix && rest != "???") {
    return std::nullopt;
  }

  return LogEntry::StackFrame{std::string(content), std::string(address), std::string(function),
                              std::string(location)};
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

std::optional<int32_t> LogParser::extractTid(std::string_view line) {
  return splitPrefix(line).value_or(Prefix{}).standaloneThread();
}
