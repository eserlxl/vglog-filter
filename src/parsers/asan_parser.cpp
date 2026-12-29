#include "parsers/asan_parser.h"
#include "canonicalization.h"
#include <algorithm>
#include <cctype>
#include <charconv>

namespace parsers {

namespace {
using canonicalization::trim_view;

constexpr std::string_view scrubbedAddress = "0xADDR";
constexpr std::string_view buildIdStart = " (BuildId: ";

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

// "... in thread T2 (worker):" or "... (pc 0x55 bp 0x7f sp 0x7f T2)"
std::optional<int32_t> threadNumber(std::string_view text) {
  for (auto pos = text.find(" T"); pos != text.npos; pos = text.find(" T")) {
    text.remove_prefix(pos + 2);
    int32_t number = 0;
    const bool found = std::from_chars(text.data(), text.data() + text.size(), number).ec == std::errc{};
    if (found && number >= 0) return number; // T-1 is a thread that the sanitizer does not know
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
  rest = rest.substr(0, rest.rfind(buildIdStart));
  const auto word = rest.substr(0, rest.find(' '));
  // A report that was shortened by hand can lack the address: "    #1 f src/app.c:7".
  const bool hasAddress = word.starts_with("0x") || rest.substr(word.size()).starts_with(" in ");
  if (hasAddress) {
    frame.address = word;
    rest = trim_view(rest.substr(word.size()));
  }
  const bool hasFunction = !hasAddress || rest.starts_with("in ");
  if (rest.starts_with("in ")) rest.remove_prefix(3);
  rest = trim_view(rest);

  const size_t module = hasFunction ? std::min(rest.find(" (/"), rest.rfind(" (")) + 1 : 0; // npos + 1 is 0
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
    // The name of a C function has no blank, but a relative path can: "    #0 0x55 in f my dir/a b.c:3"
    // Clang also writes "operator bool" (with -g1) and "thread-local initialization routine for x".
    if (rest.find_first_of("(<[") == rest.npos && !rest.starts_with("operator ") && !rest.starts_with("thread-local "))
      space = rest.find(' ');
    if (const auto drive = rest.find(":\\"); drive != rest.npos && drive > 1) space = drive - 2; // "f C:\my dir\a.cpp:3"
    frame.function = trim_view(rest.substr(0, space));
    if (space != rest.npos) frame.location = trim_view(rest.substr(space));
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
  return line.substr(0, line.find_first_of(" :\r"));
}

// "heap-buffer-overflow on address ...", or a sentence. With print_summary=0 it is all that names the type, so
// it has to give the name that the SUMMARY line of another run has.
std::string_view headlineType(std::string_view text) {
  constexpr std::pair<std::string_view, std::string_view> sentences[] = {
      {"free on address which was not malloc()-ed", "bad-free"},
      {"requested allocation size", "allocation-size-too-big"},
      {"out of memory", "out-of-memory"},
      {"allocator is out of memory", "out-of-memory"}, // before LLVM 15
      {"specified RSS limit exceeded", "rss-limit-exceeded"},
      {"allocator exceeded the RSS limit", "rss-limit-exceeded"},
      {"calloc parameters overflow", "calloc-overflow"},
      {"reallocarray parameters overflow", "reallocarray-overflow"},
      {"pvalloc parameters overflow", "pvalloc-overflow"},
      {"invalid allocation alignment", "invalid-allocation-alignment"},
      {"invalid alignment requested in aligned_alloc", "invalid-aligned-alloc-alignment"},
      {"invalid alignment requested in posix_memalign", "invalid-posix-memalign-alignment"},
      {"to call malloc_usable_size()", "bad-malloc_usable_size"},
      {"writable-executable page usage", "w-and-x-usage"},
      {"to call __sanitizer_get_allocated_size()", "bad-__sanitizer_get_allocated_size"},
      {"bad parameters to __sanitizer_annotate_contiguous_container", "bad-__sanitizer_annotate_contiguous_container"},
      {"bad parameters to __sanitizer_annotate_double_ended_contiguous_container",
       "bad-__sanitizer_annotate_double_ended_contiguous_container"},
      {"bad parameters to __sanitizer_copy_contiguous_container_annotations",
       "bad-__sanitizer_copy_contiguous_container_annotations"}};
  for (const auto& [start, type] : sentences)
    if (text.starts_with(start)) return type;
  return text.substr(0, text.find_first_of(" :\t\r"));
}

std::string_view leakType(std::string_view line) {
  constexpr std::string_view direct = "Direct leak of ", indirect = "Indirect leak of ", size = " byte(s) in ";
  if (!line.starts_with(direct) && !line.starts_with(indirect)) return {};
  return line.contains(size) ? line.substr(0, line.find(" of ")) : std::string_view();
}

// The text behind the name of the tool. All sanitizers share the reports of the allocator.
std::optional<std::string_view> errorText(std::string_view line) {
  constexpr std::string_view tool = "Sanitizer:";
  const auto pos = line.find(tool);
  if (pos == line.npos) return std::nullopt;
  const auto front = line.substr(0, pos);
  const auto text = trim_view(line.substr(pos + tool.size()));
  // The only warning with a stack comes with detect_write_exec=1.
  const bool warning = front.ends_with("WARNING: Address") && text.starts_with("writable-executable page usage");
  if (!warning && !front.ends_with("ERROR: Address") && !front.ends_with("ERROR: Leak")) return std::nullopt;
  return text;
}

bool parseHeader(std::string_view line, LogEntry& entry) {
  if (const auto type = leakType(line); !type.empty()) {
    entry.errorType = type;
    return true;
  }
  const auto pid = consumePid(line);
  const auto text = errorText(line);
  if (!text) return false;

  auto type = *text;
  // "attempting double-free on ...", "attempting free on address which was not malloc()-ed: ..."
  constexpr std::string_view attempting = "attempting ";
  if (type.starts_with(attempting)) type.remove_prefix(attempting.size());

  entry.pid = pid.value_or(0);
  entry.errorType = headlineType(type);
  entry.tid = threadNumber(line);
  return true;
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
    if (value.find_first_not_of("0123456789abcdefABCDEF", 2) != value.npos) return false;
    if (end == line.npos) return true;
    line = trim_view(line.substr(end));
  }
  return false;
}

} // namespace

bool AsanParser::isNotice(std::string_view line) {
  return consumePid(line) && !line.starts_with(' ') && line.contains("San");
}

bool AsanParser::isErrorHeadline(std::string_view line) {
  return errorText(line).has_value() || !leakType(line).empty();
}

IParser::LineInfo AsanParser::inspect(std::string_view line) const {
  LineInfo info;
  info.startsBlock = line.starts_with("=================") || isErrorHeadline(line);
  if (line.starts_with("SUMMARY:")) {
    info.relevant = !summaryType(line).empty();
    info.endsBlock = line.starts_with("SUMMARY: AddressSanitizer:") || line.starts_with("SUMMARY: LeakSanitizer:");
  } else {
    info.relevant = line.starts_with("====") ? line.contains("ERROR:") : !trim_view(line).empty();
  }
  info.pid = consumePid(line);
  return info;
}

// A blank line ends a leak. An error without a SUMMARY line (print_summary=0) ends above the shadow bytes or ABORTING.
bool AsanParser::endsBefore(std::string_view line, std::string_view block, const LineInfo&) const {
  if (trim_view(line).empty()) return !leakType(block).empty();
  return line.starts_with("Shadow bytes around") || line.contains("==ABORTING");
}

LogEntry AsanParser::parseBlock(std::string_view rawBlock) const {
  LogEntry entry;
  entry.rawContent = rawBlock;
  entry.notesOutsideStack = true;
  bool headerFound = false;

  while (!rawBlock.empty()) {
    auto line = takeLine(rawBlock);
    if (line.ends_with('\r')) line.remove_suffix(1);
    if (line.empty()) continue;
    if (!headerFound && parseHeader(line, entry)) {
      headerFound = true;
      continue;
    }

    // Further lines name the threads that freed or allocated the memory.
    auto text = trim_view(line);
    if (consumePid(text)) text = trim_view(text);
    if (!entry.tid && entry.stackFrames.empty() &&
        (text.starts_with("READ of size ") || text.starts_with("WRITE of size "))) {
      entry.tid = threadNumber(text);
    }

    if (const auto type = summaryType(line); !type.empty()) {
      entry.errorType = type;
      continue;
    }

    // Two variables with one name: "[1] size=32 'limits' src/m.c:1 in PROGRAM". The stacks below it lead only to the
    // start of the program.
    if (const auto name = text.find('\''); text.starts_with("[1] size=") && name != text.npos) {
      const auto end = text.rfind("' ");
      auto place = text.substr(end + 2);
      place = place.substr(0, place.rfind(" in ")); // another checkout has another PROGRAM
      entry.stackFrames.push_back({std::string(text.substr(0, end + 2 + place.size())), "",
                                   std::string(text.substr(name + 1, end - name - 1)), std::string(place)});
      entry.stackTrace.emplace_back(line);
      continue;
    }

    if (auto frame = parseFrame(line)) {
      if (entry.firstStackSize == 0 && text.starts_with("#0 ")) {
        entry.firstStackSize = entry.stackFrames.size();
      }
      entry.stackFrames.push_back(std::move(*frame));
      entry.stackTrace.emplace_back(line);
    }
  }
  
  if (entry.errorType.empty()) entry.errorType = "UnknownAsanError";
  
  return entry;
}

std::string AsanParser::scrubLine(const std::string& line) const {
  // Every build of a program has an ID of its own, and an endless recursion ends some frames higher or lower in
  // every run; the same place must stay the same error.
  const std::string clean = cleanRaw(line);
  auto place = std::string_view(clean).substr(0, clean.rfind(buildIdStart));
  if (const auto address = place.find(scrubbedAddress, place.find("    #")); address != place.npos) {
    place = trim_view(place.substr(address + scrubbedAddress.size()));
    if (place.starts_with("in ")) place.remove_prefix(3);
  }
  return std::string(place);
}

std::string AsanParser::cleanRaw(const std::string& line) const {
  std::string_view text = line;
  consumePid(text);
  text = trim_view(text);
  if (text == "Register values:" || isRegisterRow(text)) return {}; // other addresses in every run

  // "requested allocation size 0x4000000000000 (0x4000000001000 after adjustments ...": sizes, no addresses
  if (line.contains("Sanitizer: ") && (line.contains("size 0x") || line.contains("allocate 0x"))) return line;
  // Without a function name the offset in the module is the only stable name of the place.
  if (const auto offset = line.find("+0x"); offset != line.npos) {
    if (const auto frame = parseFrame(line); frame && frame->function.empty())
      return canonicalization::replaceAddresses(line.substr(0, offset), scrubbedAddress) + line.substr(offset);
  }
  return canonicalization::replaceAddresses(line, scrubbedAddress);
}

} // namespace parsers

