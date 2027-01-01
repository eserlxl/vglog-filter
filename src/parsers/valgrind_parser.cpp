#include "parsers/valgrind_parser.h"
#include "log_parser.h"
#include "canonicalization.h"

#include <algorithm>

namespace parsers {

namespace {

// Helgrind writes an error in several paragraphs and names the locks of a race above its headline.
constexpr std::string_view raceHeadline = "== Possible data race during ";
constexpr std::string_view lockNote = "==  Lock at ";
constexpr std::string_view separator = "== ---"; // Helgrind draws a line above every error

bool matchesStartPattern(std::string_view line) noexcept {
  static constexpr std::string_view startKeys[] = {
      "Invalid read",     "Invalid write",      "Syscall param",   "Use of uninitialised",
      "Conditional jump", " blocks are ",       "Process terminating",
      "Invalid free",     "Mismatched ",        "Jump to the invalid address",
      "Source and destination overlap", "() with size 0",
      "Uninitialised byte(s) found during client check request",
      "Unaddressable byte(s) found during client check request",
      "Illegal memory pool address", "has a fishy (possibly negative) value",
      "Invalid alignment value", "Invalid size value", "() invalid size value:",
      "valgrind: Unrecognised instruction", // a warning can stand right above it
      "Unsafe allocation with size of zero", "Possible data race during",
      "Conflicting load by thread", "Conflicting store by thread",
      "Mutex not locked by calling thread", "Thread #",
      "File descriptor ", "Open file descriptor ", "Open AF_", "Open pf-", "Open socket ",
      "FILE DESCRIPTORS: ", "Undestroyed ", "_chk: buffer overflow detected ***", "failed and should throw an exception",
      "Program aborting because of call to "};
  return LogEntry::isErrorCount(line) ||
         std::ranges::any_of(startKeys, [line](std::string_view key) { return line.contains(key); });
}

} // namespace

std::optional<std::string> ValgrindParser::lastMessage(std::string_view line) {
  const auto start = line.find("**");
  const auto end = start == line.npos ? start : line.find("** ", start + 2);
  if (end == line.npos) return std::nullopt;
  const auto text = line.substr(end + 3);
  if (!text.contains("_chk: buffer overflow detected ***") && !text.contains("failed and should throw an exception") &&
      !text.starts_with("   cannot throw exceptions ") && !text.starts_with("Program aborting because of call to ")) return std::nullopt;
  return std::string(line).replace(start, 2, "==").replace(end, 2, "==");
}

IParser::LineInfo ValgrindParser::inspect(std::string_view line) const {
  const auto prefix = LogParser::splitPrefix(line);
  if (!prefix) return {};
  const auto content = prefix->content;
  // Every message ends with an empty line, but none follows the last line of a process.
  if (content.empty()) return {.pid = prefix->pid, .endsBlock = true};
  return {.pid = prefix->pid,
          .startsBlock = (prefix->indent <= 1 && matchesStartPattern(content)) || prefix->standaloneThread(),
          // Without a blank behind the prefix a sanitizer speaks about itself.
          .relevant = prefix->indent > 0 || !content.contains("San"),
          .endsBlock = content.starts_with("ERROR SUMMARY: ")};
}

bool ValgrindParser::isBlockIntro(std::string_view lastPart, std::string_view headline) const {
  const auto first = lastPart.substr(0, lastPart.find('\n'));
  // "Thread N:" belongs to the line directly below it.
  return (first.contains(lockNote) && headline.contains(raceHeadline)) || LogEntry::isErrorCount(first) ||
         (first.size() + 1 == lastPart.size() && LogParser::extractTid(first) && !LogParser::extractTid(headline));
}

bool ValgrindParser::mayContinue(std::string_view lastPart) const {
  // Asked at every empty line, so a long line must not be read each time. The headlines meant here are short.
  const auto end = lastPart.substr(0, 1000).find('\n');
  if (end == lastPart.npos) return false;
  const auto headline = lastPart.substr(0, end);
  if (headline.contains(raceHeadline)) {
    // The last paragraph of a race describes the address. The others were looked at when they ended.
    const auto paragraph = lastPart.substr(lastPart.rfind("\n\n") + 1);
    return !paragraph.contains("==  Address ") && !paragraph.contains("==  Location ");
  }
  // Helgrind writes the rule directly below the count.
  const auto rest = lastPart.substr(headline.size() + 1);
  return headline.contains(lockNote) || headline.contains(": lock order \"") ||
         (LogEntry::isErrorCount(headline) && rest.substr(0, rest.find('\n')).contains(separator));
}

bool ValgrindParser::endsBefore(std::string_view line, std::string_view block, const LineInfo& info) const {
  return block.ends_with("\n\n") && (line.contains(separator) || info.endsBlock);
}

LogEntry ValgrindParser::parseBlock(std::string_view rawBlock) const {
  std::string raw(rawBlock);
  if (rawBlock.substr(0, rawBlock.find('\n')).contains(lockNote) && rawBlock.contains(raceHeadline)) {
    // Every entry begins with its headline.
    const auto headline = rawBlock.rfind('\n', rawBlock.find(raceHeadline)) + 1;
    auto locks = rawBlock.substr(0, headline);
    if (locks.ends_with("\n\n")) locks.remove_suffix(1);
    raw = std::string(rawBlock.substr(headline)).append("\n").append(locks);
  }

  std::string_view lines = raw;
  auto first = takeLine(lines);
  if (!lines.empty() && LogParser::extractTid(first)) first = takeLine(lines);
  auto entry = LogParser::parseHeader(first).value_or(LogEntry{});
  
  // Reports print the type in lines of their own, and a '\r' would end such a line early.
  entry.errorType = entry.errorType.substr(0, entry.errorType.find('\r'));

  while (!lines.empty()) {
    const auto line = takeLine(lines);
    const auto prefix = LogParser::splitPrefix(line);
    auto content = prefix ? prefix->content : line;
    while (content.ends_with('\r')) content.remove_suffix(1);

    // Two-space notes can end in a source location just like a frame.
    auto frame = !prefix || prefix->indent >= 3 ? LogParser::parseFrameStructured(content)
                                               : std::nullopt;
    if (frame) {
      entry.stackFrames.push_back(std::move(*frame));
    } else if (entry.firstStackSize == 0) {
      entry.firstStackSize = entry.stackFrames.size();
    }
    if (!content.empty()) entry.stackTrace.emplace_back(content);
  }
  entry.rawContent = std::move(raw);
  
  return entry;
}

std::string ValgrindParser::scrubLine(const std::string& line) const {
  std::string text = canonicalization::canon(LogParser::removePrefix(line));
  // "main (in /builds/1/app)": of a source file Valgrind names no folder either.
  if (text.ends_with(')') && text.contains(" (in ")) {
    const auto frame = LogParser::parseFrameStructured(text); // nothing for a source file, whose line is "LINE" now
    const auto folder = frame ? frame->location.rfind('/') : text.npos;
    if (folder != text.npos) text.erase(text.size() - frame->location.size() + 2, folder - 2);
  }
  return text;
}

std::string ValgrindParser::cleanRaw(const std::string& line) const {
  // It holds no address, but can hold "by : ". The first look is for speed.
  if (line.contains("Command: ") && LogParser::removePrefix(line).starts_with("Command: ")) return line;
  std::string out = canonicalization::replaceAddresses(line, "");
  for (auto token : {std::string_view{"at : "}, std::string_view{"by : "}}) {
    std::size_t pos = 0;
    while ((pos = out.find(token, pos)) != std::string::npos) {
      out.erase(pos, token.size());
    }
  }
  return out;
}

} // namespace parsers

