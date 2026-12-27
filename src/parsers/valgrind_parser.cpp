#include "parsers/valgrind_parser.h"
#include "log_parser.h"
#include "canonicalization.h"

#include <algorithm>
#include <cctype>

namespace parsers {

ValgrindParser::ValgrindParser() {
  startKeys = {
      "Invalid read",     "Invalid write",      "Syscall param",   "Use of uninitialised",
      "Conditional jump", "bytes in ",          "still reachable", "possibly lost",
      "definitely lost",  "Process terminating",
      "Invalid free",     "Mismatched ",        "Jump to the invalid address",
      "Source and destination overlap", "realloc() with size 0",
      "Uninitialised byte(s) found during client check request",
      "Unaddressable byte(s) found during client check request",
      "Illegal memory pool address", "has a fishy (possibly negative) value",
      "Invalid alignment value", "Invalid size value", "() invalid size value:",
      "Unsafe allocation with size of zero", "Possible data race during",
      "Conflicting load by thread", "Conflicting store by thread",
      "Mutex not locked by calling thread", "Thread #",
      "File descriptor ", "Open file descriptor ", "Open AF_", "Open pf-", "Open socket ",
      "FILE DESCRIPTORS: "};
}

bool ValgrindParser::matchesStartPattern(std::string_view line) const noexcept {
  for (const auto& k : startKeys) {
    if (line.find(k) != std::string_view::npos)
      return true;
  }
  return false;
}

bool ValgrindParser::isBlockStart(std::string_view line) const {
  const auto prefix = LogParser::splitPrefix(line);
  return prefix && ((prefix->indent <= 1 && matchesStartPattern(prefix->content)) ||
                    (prefix->content.starts_with("Thread ") && extractTid(line).has_value()));
}

bool ValgrindParser::isBlockIntro(std::string_view block) const {
  // valgrind -s repeats every error below a line of the second kind. It is short and the first one of its block,
  // and a search through a long block at every headline would take quadratic time.
  const auto start = block.substr(0, 64);
  return extractTid(block).has_value() || start.substr(0, start.find('\n')).contains(" errors in context ");
}

bool ValgrindParser::isBlockEnd(std::string_view line) const {
  // Every message ends with an empty line, but none follows the last line of a process.
  const auto prefix = LogParser::splitPrefix(line);
  return prefix && (prefix->content.empty() || prefix->content.starts_with("ERROR SUMMARY: "));
}

bool ValgrindParser::isRelevant(std::string_view line) const {
  const auto prefix = LogParser::splitPrefix(line);
  return prefix && !prefix->content.empty();
}

LogEntry ValgrindParser::parseBlock(std::string_view rawBlock) const {
  LogEntry entry;
  entry.rawContent = rawBlock;

  std::string_view sv = rawBlock;
  if (sv.empty()) return entry;

  size_t first_eol = sv.find('\n');
  if (first_eol == std::string_view::npos) first_eol = sv.size();
  std::string_view first_line = sv.substr(0, first_eol);

  auto header = LogParser::parseHeader(first_line);
  if (first_eol + 1 < sv.size() && extractTid(first_line)) {
    sv.remove_prefix(first_eol + 1);
    first_eol = std::min(sv.find('\n'), sv.size());
    first_line = sv.substr(0, first_eol);
    header = LogParser::parseHeader(first_line);
  }
  if (header) {
    entry.pid = header->pid;
    entry.errorType = std::move(header->errorType);
    entry.tid = header->tid;
    entry.timestamp = std::move(header->timestamp);
  } else {
    entry.errorType = LogParser::removePrefix(first_line);
  }
  
  // Reports print the type in lines of their own, and a '\r' would end such a line early.
  entry.errorType = entry.errorType.substr(0, entry.errorType.find('\r'));

  // Stack frames
  size_t pos = first_eol + 1;
  while (pos < sv.size()) {
    size_t eol = sv.find('\n', pos);
    if (eol == std::string_view::npos) eol = sv.size();
    
    std::string_view line = sv.substr(pos, eol - pos);
    const auto prefix = LogParser::splitPrefix(line);
    std::string s_content{prefix ? prefix->content : line};

    // Trim content
    while (!s_content.empty() && (s_content.back() == '\n' || s_content.back() == '\r')) {
       s_content.pop_back();
    }

    // Two-space notes can end in a source location just like a frame.
    auto frame = !prefix || prefix->indent >= 3 ? LogParser::parseFrameStructured(s_content)
                                                : std::nullopt;
    if (frame) {
      entry.stackFrames.push_back(std::move(*frame));
    } else if (entry.firstStackSize == 0) {
      entry.firstStackSize = entry.stackFrames.size();
    }
    if (!s_content.empty()) entry.stackTrace.push_back(std::move(s_content));
    pos = eol + 1;
  }
  
  return entry;
}

std::string ValgrindParser::scrubLine(const std::string& line) const {
  // Use canonicalization::canon helper? 
  // LogProcessor used `canon(processed)` which does aggressive normalization.
  // It also used `replacePatterns` for raw scrubbing.
  // `scrubLine` is intended for signature generation?
  // The IParser interface said "Cleans a line for signature generation".
  // So yes, `canon`.
  // Wait, `LogProcessor` logic:
  //   auto rawLine = processRawLine(processed); (Scrub params like 0x...)
  //   raw.append(rawLine)
  //   sig.append(canon(processed))
  
  // So `scrubLine` should correspond to `canon`.
  // But wait, `LogProcessor` separated `raw` accumulation and `sig` accumulation.
  // `parseBlock` takes `rawBlock`.
  // `LogProcessor` generates signature from `sigLines` which are `canon(processed)`.
  // Does `parseBlock` need to generate signature? 
  // `LogEntry` has `signature` field.
  // `LogProcessor` passed signature TO `parseEntry`.
  
  // I should probably move signature generation INTO `parseBlock`?
  // Or expose `scrubLine` so `LogProcessor` can build the signature.
  // The interface has `scrubLine`.
  
  return canonicalization::canon(LogParser::removePrefix(line));
}

std::string ValgrindParser::cleanRaw(const std::string& line) const {
  std::string out = line;
  {
    std::size_t pos = 0;
    while ((pos = out.find("0x", pos)) != std::string::npos) {
      std::size_t j = pos + 2;
      while (j < out.size() && std::isxdigit(static_cast<unsigned char>(out[j])))
        ++j;
      if (j > pos + 2)
        out.erase(pos, j - pos);
      else
        ++pos;
    }
  }
  for (auto token : {std::string_view{"at : "}, std::string_view{"by : "}}) {
    std::size_t pos = 0;
    while ((pos = out.find(token, pos)) != std::string::npos) {
      out.erase(pos, token.size());
    }
  }
  return out;
}


std::optional<int32_t> ValgrindParser::extractPid(std::string_view line) const {
  if (const auto prefix = LogParser::splitPrefix(line))
    return prefix->pid;
  return std::nullopt;
}

// "Thread 2:" and "Thread 2 NAME:" stand on a line of their own above the headline.
std::optional<int32_t> ValgrindParser::extractTid(std::string_view line) const {
  const auto prefix = LogParser::splitPrefix(line);
  if (prefix && prefix->content.starts_with("Thread ")) {
    const auto header = LogParser::parseHeader(prefix->content);
    if (header && header->errorType.empty())
      return header->tid;
  }
  return std::nullopt;
}

} // namespace parsers

