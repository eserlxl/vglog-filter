#include "parsers/asan_parser.h"
#include "canonicalization.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <sstream>

namespace parsers {

namespace {
using canonicalization::trim_view;

constexpr std::string_view scrubbedAddress = "0xADDR";

// With log_exe_name=1 the prefix is ==PROGRAM==PID==.
std::optional<int32_t> consumePid(std::string_view& line) {
  if (!line.starts_with("==")) return std::nullopt;
  size_t start = 2;
  for (int group = 0; group < 2; ++group) {
    const auto end = line.find("==", start);
    if (end == line.npos) return std::nullopt;
    int32_t pid = 0;
    const auto [ptr, ec] = std::from_chars(line.data() + start, line.data() + end, pid);
    if (ec == std::errc{} && ptr == line.data() + end && pid > 0) {
      line.remove_prefix(end + 2);
      return pid;
    }
    start = end + 2;
  }
  return std::nullopt;
}

// "    #1 0x55efa6 in f(int, char*) src/app.c:7", or without a source line
// "    #0 0x7fbf2a in free (/usr/lib/libasan.so.8+0x12ae91) (BuildId: b8a42410)"; " in free" can be missing.
std::optional<LogEntry::StackFrame> parseFrame(std::string_view line) {
  constexpr std::string_view start = "    #";
  const auto hash = line.find(start);
  if (hash == line.npos) return std::nullopt;
  std::string_view rest = line.substr(hash + start.size());
  const auto numberEnd = rest.find_first_not_of("0123456789");
  if (numberEnd == 0 || numberEnd == rest.npos || rest[numberEnd] != ' ') return std::nullopt;
  rest = trim_view(rest.substr(numberEnd));

  LogEntry::StackFrame frame;
  frame.raw = line;
  frame.address = rest.substr(0, rest.find(' '));
  rest.remove_prefix(frame.address.size());
  if (const auto buildId = rest.rfind(" (BuildId: "); buildId != rest.npos) {
    rest = rest.substr(0, buildId);
  }
  const bool hasFunction = rest.starts_with(" in ");
  rest = trim_view(hasFunction ? rest.substr(4) : rest);

  size_t module = 0;
  if (hasFunction) {
    auto space = rest.find(" (/");
    if (space == rest.npos) space = rest.rfind(" (");
    if (space != rest.npos) module = space + 1;
  }
  const auto offset = rest.rfind("+0x");
  if (rest.ends_with(')') && rest.substr(module).starts_with('(') && offset != rest.npos && offset > module) {
    frame.function = trim_view(rest.substr(0, module));
    frame.location.append("in ").append(rest.substr(module + 1, offset - module - 1)); // as Valgrind writes it
  } else if (hasFunction) {
    // Demangled names can contain division, as in S<(sizeof(int) / 4)>::f().
    size_t depth = 0;
    size_t space = rest.npos;
    for (size_t i = 0; i + 1 < rest.size(); ++i) {
      if (rest[i] == '(') ++depth;
      else if (rest[i] == ')' && depth > 0) --depth;
      else if (rest[i] == ' ') {
        space = i;
        if (depth == 0 && rest[i + 1] == '/' && i + 2 < rest.size() && rest[i + 2] != ' ') break;
      }
    }
    frame.function = trim_view(rest.substr(0, space));
    if (space != rest.npos) frame.location = rest.substr(space + 1);
  } else {
    frame.location = rest;
  }
  return frame;
}

// The type in "SUMMARY: AddressSanitizer: double-free src/app.c:7 in f"; a leak report has a number there.
std::string_view summaryType(std::string_view line) {
  constexpr std::string_view prefix = "SUMMARY: AddressSanitizer: ";
  const auto pos = line.find(prefix);
  if (pos == line.npos) return {};
  line = trim_view(line.substr(pos + prefix.size()));
  if (line.empty() || !std::isalpha(static_cast<unsigned char>(line.front()))) return {};
  return line.substr(0, line.find(' '));
}

std::string_view leakType(std::string_view line) {
  if (line.starts_with("Direct leak of ")) return "Direct leak";
  if (line.starts_with("Indirect leak of ")) return "Indirect leak";
  return {};
}

bool isRegisterRow(std::string_view line) {
  const auto isNameChar = [](unsigned char c) { return std::isalnum(c) || c == '_'; };
  while (!line.empty()) {
    const auto eq = line.find('=');
    if (eq == line.npos) return false;
    const auto reg = trim_view(line.substr(0, eq));
    if (reg.empty() || !std::ranges::all_of(reg, isNameChar)) return false;

    line = trim_view(line.substr(eq + 1));
    const auto end = line.find_first_of(" \t");
    const auto value = line.substr(0, end);
    if (!value.starts_with("0x") || value.size() == 2) return false;
    if (value != scrubbedAddress && value.find_first_not_of("0123456789abcdefABCDEF", 2) != value.npos)
      return false;
    if (end == line.npos) return true;
    line = trim_view(line.substr(end));
  }
  return false;
}

} // namespace

bool AsanParser::isBlockStart(std::string_view line) const {
  if (line.starts_with("=================")) return true;
  if (line.find("ERROR: AddressSanitizer:") != std::string_view::npos) return true;
  return line.contains("ERROR: LeakSanitizer:") || !leakType(line).empty();
}

bool AsanParser::isBlockEnd(std::string_view line) const {
  return line.starts_with("SUMMARY: AddressSanitizer:") || line.starts_with("SUMMARY: LeakSanitizer:");
}

// A blank line ends a leak. An error without a SUMMARY line (print_summary=0) ends above the shadow bytes or ABORTING.
bool AsanParser::endsBefore(std::string_view line, std::string_view block) const {
  if (trim_view(line).empty()) return !leakType(block).empty();
  return line.starts_with("Shadow bytes around") || line.contains("==ABORTING");
}

bool AsanParser::isRelevant(std::string_view line) const {
  if (line.starts_with("====") && line.find("ERROR:") == std::string_view::npos) return false;
  if (line.starts_with("SUMMARY:")) return !summaryType(line).empty();
  return !trim_view(line).empty();
}

std::optional<AsanParser::ParsedHeader> AsanParser::parseHeader(std::string_view line) const {
  const auto pid = consumePid(line);
  constexpr std::string_view prefix = "ERROR: AddressSanitizer:";
  const auto err_pos = line.find(prefix);
  if (err_pos == line.npos) return std::nullopt;

  ParsedHeader h;
  h.pid = pid.value_or(0);
  size_t type_start = err_pos + prefix.size();
  // Trim spaces
  while (type_start < line.size() && line[type_start] == ' ') type_start++;

  // "attempting double-free on ...", "attempting free on address which was not malloc()-ed: ..."
  constexpr std::string_view attempting = "attempting ";
  if (line.substr(type_start).starts_with(attempting)) type_start += attempting.size();

  // Find next space or punctuation? Usually type ends with space "heap-buffer-overflow on..."
  size_t type_end = line.find_first_of(" \t\r", type_start);
  if (type_end == std::string_view::npos) type_end = line.size();
  
  h.errorType = std::string(line.substr(type_start, type_end - type_start));
  return h;
}

LogEntry AsanParser::parseBlock(std::string_view rawBlock) const {
  LogEntry entry;
  entry.rawContent.reserve(rawBlock.size());
  
  std::istringstream iss{std::string(rawBlock)};
  std::string line_str;
  
  bool headerFound = false;
  
  while (std::getline(iss, line_str)) {
    auto text = trim_view(line_str);
    if (consumePid(text)) text = trim_view(text);
    if (text == "Register values:" || isRegisterRow(text)) continue;

    entry.rawContent.append(line_str);
    if (!iss.eof()) entry.rawContent.push_back('\n');
    if (!line_str.empty() && line_str.back() == '\r') {
      line_str.pop_back();
    }
    if (line_str.empty()) continue;
    std::string_view line = line_str;
    
    if (!headerFound) {
      if (line.starts_with("====") && line.find("ERROR:") == std::string_view::npos) {
          // Separator
          continue;
      }
      if (const auto type = leakType(line); !type.empty()) {
        entry.errorType = type;
        headerFound = true;
        continue;
      }
      auto h = parseHeader(line);
      if (h) {
          entry.pid = h->pid;
          entry.errorType = h->errorType;
          headerFound = true;
          continue;
      }
    }

    if (const auto type = summaryType(line); !type.empty()) {
      entry.errorType = type;
      continue;
    }

    if (auto frame = parseFrame(line)) {
      if (entry.firstStackSize == 0 && text.starts_with("#0 ")) {
        entry.firstStackSize = entry.stackFrames.size();
      }
      entry.stackFrames.push_back(std::move(*frame));
      entry.stackTrace.push_back(std::move(line_str));
    }
  }
  
  if (entry.errorType.empty()) entry.errorType = "UnknownAsanError";
  
  return entry;
}

std::string AsanParser::scrubLine(const std::string& line) const {
  // Without a function name the offset in the module is the only stable name of the place.
  const auto frame = parseFrame(line);
  const bool nameless = frame && frame->function.empty();
  // Remove addresses 0x...
  std::string out = line;
  size_t pos = 0;
  while ((pos = out.find("0x", pos)) != std::string::npos) {
      if (out.compare(pos, scrubbedAddress.size(), scrubbedAddress) == 0) {
          pos += scrubbedAddress.size();
          continue;
      }
      size_t end = pos + 2;
      while (end < out.size() && std::isxdigit(static_cast<unsigned char>(out[end]))) end++;
      if (nameless && pos > 0 && out[pos - 1] == '+') {
          pos = end;
          continue;
      }
      out.replace(pos, end - pos, scrubbedAddress);
      pos += scrubbedAddress.size();
  }
  
  // Remove line numbers from location if present?
  // Use generic canonical logic if possible or custom.
  // For signature, we care about function names.
  return out;
}

std::string AsanParser::cleanRaw(const std::string& line) const {
    // Reuse scrubLine logic for now, as ASAN raw scrubbing requirement is similar (addresses)
    return scrubLine(line);
}


std::optional<int32_t> AsanParser::extractPid(std::string_view line) const {
  return consumePid(line);
}

} // namespace parsers

