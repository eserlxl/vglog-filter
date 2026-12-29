// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "log_processor.h"

#include "canonicalization.h"
#include "config_loader.h"
#include "file_utils.h"
#include "log_parser.h"
#include "signal_handler.h"
#include "source_loader.h"
#include "parsers/valgrind_parser.h"
#include "parsers/asan_parser.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <span>
#include <string>
#include <utility>

using namespace canonicalization;
using namespace std::string_view_literals; // starts_with("text") is a call with strlen(), starts_with("text"sv) is not

namespace {

constexpr std::size_t kOneMB = 1024 * 1024;

constexpr std::size_t PROGRESS_REPORT_INTERVAL = kOneMB; // 1MB
constexpr std::size_t MAX_LINE_LENGTH = kOneMB;      // 1MB per line
constexpr std::size_t MAX_BLOCK_SIZE = 10 * kOneMB; // 10MB per block

constexpr size_t RESERVE_SIZE_SEEN = 256;
constexpr std::size_t MAX_PENDING_PER_JOB = 4;

const parsers::ValgrindParser valgrindParser;
const parsers::AsanParser asanParser;

// Removes the text that stands in front of every line of a report. In a time stamp the digits differ, and their
// number too: "kubectl logs --timestamps" drops the zeros at the end, and journalctl puts blanks in front of "9.370".
bool removeReportPrefix(std::string_view& line, std::string_view prefix) {
  const auto skipNumber = [](std::string_view& text) {
    const auto start = std::min(text.find_first_not_of(' '), text.size());
    const auto end = std::min(text.find_first_not_of("0123456789", start), text.size());
    if (start == end) return false;
    text.remove_prefix(end);
    return true;
  };
  auto rest = line;
  while (!prefix.empty()) {
    if (skipNumber(prefix)) {
      if (!skipNumber(rest)) return false;
    } else if (rest.empty() && prefix.find_first_not_of(' ') == prefix.npos) {
      break; // an empty line, whose blanks are cut
    } else if (rest.empty() || rest.front() != prefix.front()) {
      return false;
    } else {
      rest.remove_prefix(1);
      prefix.remove_prefix(1);
    }
  }
  line = rest;
  return true;
}

const parsers::IParser* selectParser(SanitizerType type, const parsers::IParser* current = &valgrindParser,
                                     std::string_view line = {}) {
  if (type == SanitizerType::Valgrind) return &valgrindParser;
  if (type == SanitizerType::Asan) return &asanParser;

  // One input can contain reports from both tools.
  if (parsers::AsanParser::isErrorHeadline(line)) return &asanParser;
  if (current == &valgrindParser) return current;

  // ASan explanations such as "==7==Hint: ..." have no space after the PID.
  const auto prefix = LogParser::splitPrefix(line);
  return prefix && prefix->indent >= 1 ? &valgrindParser : current;
}

// Such an input would look like a log without errors.
void rejectBinaryInput(std::string_view line) {
  constexpr std::pair<std::string_view, std::string_view> formats[] = {
      {"\x1f\x8b", "gzip -dc FILE | vglog-filter"}, {"\x28\xb5\x2f\xfd", "zstd -dc FILE | vglog-filter"},
      {"\xfd" "7zXZ\0"sv, "xz -dc FILE | vglog-filter"}, {"BZh", "bzip2 -dc FILE | vglog-filter"},
      {"PK\x03\x04", "unzip FILE"}, // often holds several logs
      {"\xff\xfe", "iconv -f UTF-16 -t UTF-8 FILE | vglog-filter"}}; // Windows PowerShell writes UTF-16
  for (const auto& [magic, command] : formats) {
    if (line.starts_with(magic)) {
      throw std::runtime_error("This input is not plain text. Convert it first, for example with " +
                               std::string(command));
    }
  }
}

void validateBlockSize(std::size_t s) {
  if (s > MAX_BLOCK_SIZE) {
    throw std::runtime_error("Block too large (max " + std::to_string(MAX_BLOCK_SIZE) + " bytes)");
  }
}

// A line of the program's own JSON output
bool isJsonRecord(std::string_view line) {
  return line.starts_with(R"({"type":"record","raw":")") || line.starts_with(R"([{"type":"record","raw":")");
}

// Another thread can run into the same error in the next run: "... by thread #3", "recursion count 1, owner 4."
// Sizes follow the input: "fishy (possibly negative) value: -33", "overlap in strncpy(, , 5)" behind the addresses.
std::string withoutChangingParts(std::string text) {
  for (const std::string_view name :
       {"Thread #", " thread #", " thread ", "(thread ", ", owner ", "negative) value: -", "(, , "}) {
    for (auto pos = text.find(name); pos != std::string::npos; pos = text.find(name, pos)) {
      pos += name.size();
      const auto end = text.find_first_not_of("0123456789", pos);
      if (end > pos) {
        text.replace(pos, end - pos, "N");
      }
    }
  }
  // Another build can have a copy of a function: "load.isra.0.cold (a.c:LINE)", "load(int) [clone .isra.0] (a.cc:LINE)",
  // "load(int) (.llvm.123) a.cc:LINE". A file such as "x.part.1.c" keeps its name. From the end, as one can follow another.
  static constexpr std::string_view endings[] = {".constprop.", ".isra.", ".part.", ".lto_priv.", ".llvm.", ".__uniq.", ".cold.", ".cold"};
  for (auto pos = text.size(); pos > 0 && (pos = text.rfind('.', pos - 1)) != std::string::npos;) {
    const auto rest = std::string_view(text).substr(pos);
    const auto name = std::ranges::find_if(endings, [rest](std::string_view ending) { return rest.starts_with(ending); });
    const auto length = name == std::end(endings) ? 0 : rest.find_first_not_of("0123456789", name->size()); // every line has its '\n'
    if (length == 0 || (length > name->size()) != name->ends_with('.') || !" ])\n"sv.contains(rest[length])) continue;
    text.erase(pos, length);
    for (const std::string_view front : {" [clone ", " ("}) {
      if (std::string_view(text).substr(0, pos).ends_with(front) && (text[pos] == ']' || text[pos] == ')')) {
        pos -= front.size();
        text.erase(pos, front.size() + 1);
      }
    }
  }
  return text;
}

} // namespace

void throwIfReadFailed(bool failed) {
  if (failed && !signalHandler::isStopRequested()) {
    throw std::runtime_error("Input is incomplete (missing or damaged file, no gzip/zstd program, "
                             "or lost connection)");
  }
}

LogProcessor::LogProcessor(const Options& options, ILogWriter& logWriter, bool signatures)
    : opt(options), writer(logWriter), filter(options.filter), needsSignatures(signatures) {
  seen.reserve(RESERVE_SIZE_SEEN);

  // Keep --max-errors serial so processing stops at the same input line.
  if (opt.jobs > 1 && opt.filter.maxErrors == 0) {
    threadPool = std::make_unique<ThreadPool>(opt.jobs);
  }
}

LogProcessor::~LogProcessor() = default;

template <typename NextLine>
void LogProcessor::processInput(NextLine&& nextLine, std::size_t totalBytes, bool trimWhileReading,
                                std::size_t lineNumber) {
  const auto start = [this] {
    clearCurrentState();
    reportPrefix.clear();
    parser = selectParser(opt.sanitizerType);
  };
  start();
  const auto linesBeforeInput = stats.linesRead;
  const auto bytesBeforeInput = stats.bytesProcessed;
  std::size_t progressBytes = 0;
  std::size_t nextProgress = PROGRESS_REPORT_INTERVAL;
  // shortcut: a pipe cannot be rewound, so memory grows with the input after the last marker.
  std::vector<RawBlock> heldBlocks;
  auto* blockBuffer = trimWhileReading ? &heldBlocks : nullptr;
  const auto finish = [&] {
    // First of all, so that neither a result nor an error stands behind "Processing ..." on its line.
    if (opt.showProgress) {
      reportProgress(totalBytes > 0 ? std::min(progressBytes, totalBytes) : progressBytes, totalBytes,
                     opt.filename, true);
    }
    if (trimWhileReading && signalHandler::consumeReloadRequest()) {
      reloadConfig();
    }
    for (auto& block : heldBlocks) {
      if (maxErrorsReached()) {
        break;
      }
      submit(std::move(block));
    }
    drain();
  };
  std::string_view line;
  try {
    while (!signalHandler::isStopRequested() && !maxErrorsReached() && nextLine(line)) {
      if (signalHandler::consumeReloadRequest()) {
        // Let workers finish queued blocks under the old rules before replacing the filter they read.
        drain();
        reloadConfig();
      }
      if (signalHandler::isStopRequested()) {
        break;
      }
      progressBytes += line.size() + 1;
      if (opt.showProgress && progressBytes >= nextProgress &&
          (totalBytes == 0 || progressBytes < totalBytes)) {
        reportProgress(progressBytes, totalBytes, opt.filename);
        nextProgress = (progressBytes / PROGRESS_REPORT_INTERVAL + 1) * PROGRESS_REPORT_INTERVAL;
      }
      // Diagnostics count lines above the marker too, unlike the statistics.
      if (++lineNumber == 1) rejectBinaryInput(line);
      if (trimWhileReading && isMarker(line)) {
        start();
        heldBlocks.clear();
        stats.linesRead = linesBeforeInput;
        stats.bytesProcessed = bytesBeforeInput;
        continue;
      }
      stats.linesRead++;
      if (line.starts_with("<valgrindoutput>"sv)) {
        throw std::runtime_error("Valgrind's XML output is not supported. Run Valgrind without --xml=yes.");
      }
      if (isJsonRecord(line)) {
        throw std::runtime_error("This is a JSON report of vglog-filter. Use the log that it was made from.");
      }
      if (line.size() > MAX_LINE_LENGTH) {
        throw std::runtime_error("Line too long (max " + std::to_string(MAX_LINE_LENGTH) + " bytes) at line " +
                                 std::to_string(lineNumber));
      }
      stats.bytesProcessed += line.size() + 1;
      processLine(line, lineNumber, blockBuffer);
    }
    endBlocks(blockBuffer);
  } catch (...) {
    finish(); // what was complete before the error is still written, as in a serial run
    throw;
  }
  finish();
}

void LogProcessor::processStream(std::istream& in) {
  currentThreads.clear();
  threadLines.clear();
  const auto start = in.tellg(); // -1 for an input that cannot be read twice
  std::size_t totalBytes = 0;
  if (opt.showProgress && start != std::streampos(-1)) {
    in.seekg(0, std::ios::end);
    totalBytes = static_cast<std::size_t>(in.tellg() - start);
    in.seekg(start);
  }
  std::string line;
  bool trimWhileReading = false;
  bool scanFailed = false;
  std::size_t markerLine = 0;
  if (opt.trim) {
    trimWhileReading = start == std::streampos(-1);
    if (!trimWhileReading) {
      auto afterMarker = start;
      decltype(currentThreads) threadsAtMarker;
      try {
        std::size_t lineNumber = 0;
        bool xml = false; // The text of a report is no marker, or the report would look like a log without errors.
        while (!signalHandler::isStopRequested() && std::getline(in, line)) {
          if (++lineNumber == 1) rejectBinaryInput(line);
          std::string_view text = line; // A CI service can add the time in front.
          if (text.ends_with('\r')) text.remove_suffix(1);
          xml = xml ? !text.ends_with("</valgrindoutput>"sv)
                    : text.starts_with("<valgrindoutput>"sv) || text.ends_with("</protocolversion>"sv);
          if (!xml && isMarker(line)) {
            if (in.eof()) {
              in.clear(); // tellg also needs a good state on a last line without a newline
            }
            afterMarker = in.tellg();
            markerLine = lineNumber;
            threadsAtMarker = currentThreads;
          } else {
            noteThread(line);
          }
        }
      } catch (const std::ios_base::failure&) {
        if (!in.bad()) {
          throw;
        }
      }
      scanFailed = in.bad();
      in.clear();
      if (!in.seekg(afterMarker)) {
        throw std::runtime_error("Could not seek to the start of the log entries");
      }
      currentThreads = std::move(threadsAtMarker);
      const auto offset = static_cast<std::size_t>(afterMarker - start);
      totalBytes -= std::min(totalBytes, offset);
    }
  }
  processInput(
      [&](std::string_view& out) {
        if (!std::getline(in, line))
          return false;
        out = line;
        return true;
      },
      totalBytes, trimWhileReading, markerLine);
  throwIfReadFailed(scanFailed || in.bad());
}

// RAII wrapper for getline buffer
struct LineBuffer {
  char* data = nullptr;
  size_t cap = 0;
  ~LineBuffer() { std::free(data); }
};

void LogProcessor::processStreamCFile(std::FILE* fp) {
  currentThreads.clear();
  threadLines.clear();
  LineBuffer buf;
  processInput(
      [&](std::string_view& out) {
        const ssize_t read = ::getline(&buf.data, &buf.cap, fp);
        if (read == -1)
          return false;
        auto len = static_cast<std::size_t>(read);
        if (len > 0 && buf.data[len - 1] == '\n')
          --len;
        out = std::string_view(buf.data, len);
        return true;
      },
      0, opt.trim);
  throwIfReadFailed(std::ferror(fp) != 0);
}

void LogProcessor::processLine(std::string_view line, std::size_t lineNumber, std::vector<RawBlock>* heldBlocks) {
  // Sanitizers colour their reports on a terminal, also in the middle of a name.
  std::string plain;
  size_t start = 0;
  for (auto pos = line.find("\033["); pos != line.npos; pos = line.find("\033[", pos + 2)) {
    const auto end = line.find_first_not_of("0123456789;", pos + 2);
    if (end == line.npos || line[end] != 'm') continue;
    plain.append(line.substr(start, pos - start));
    start = end + 1;
  }
  if (start != 0) {
    plain.append(line.substr(start));
    line = plain;
  }

  // With 2>&1 the program's own output can end in front of a line of Valgrind, and tools such as "ctest -V" put
  // their prefix there. In the report of a sanitizer only the headline shows where the prefix ends.
  std::size_t known = 0;
  while (known < reportPrefix.size() && removeReportPrefix(line, reportPrefix[known])) ++known;
  if (known < reportPrefix.size() && parsers::AsanParser::isErrorHeadline(line)) reportPrefix.resize(known);
  constexpr std::string_view errorMark = "##[error]";
  bool marked = false;
  const auto digitAt = [&line](size_t i) { return i < line.size() && line[i] >= '0' && line[i] <= '9'; };
  if (!line.starts_with("=="sv) || !digitAt(2)) {
    // For speed: "terminated", "Valgrind" and "Sorry." end these messages when a prefix is in front of the first line.
    const auto text = line.substr(0, line.size() - line.ends_with('\r'));
    if (line.starts_with("**"sv) || prefixed || text.ends_with('d') || text.ends_with('.')) {
      if (auto message = parsers::ValgrindParser::lastMessage(line)) line = plain = std::move(*message);
    }
    for (auto pos = line.find("=="); pos != line.npos; pos = line.find("==", pos + 1)) {
      while (pos + 2 < line.size() && line[pos + 2] == '=') ++pos; // for speed: a separator
      if (!digitAt(pos + 2)) continue;
      const auto prefix = LogParser::splitPrefix(line.substr(pos));
      if (!prefix) continue;
      auto front = line.substr(0, pos);
      if (front.ends_with("::"sv) && front.contains("::error ")) return; // --github-actions repeats a headline
      if (front.ends_with(R"("raw":")")) return checkUnread(line);
      const bool byValgrind = prefix->indent > 0 || prefix->content.empty();
      if (!byValgrind && !std::isalpha(static_cast<unsigned char>(prefix->content.front()))) continue; // "[job ==42==] "
      if (const auto name = front.rfind("=="); !byValgrind && name != front.npos && !front.substr(name).contains(' ') &&
          (name == 0 || " \t]:"sv.contains(front[name - 1]))) {
        front = front.substr(0, name); // log_exe_name=1 writes ==PROGRAM==PID==, but "[os==linux]" is a prefix
      }
      marked = front.ends_with(errorMark);
      const bool sanitizer = parsers::AsanParser::isErrorHeadline(line.substr(pos));
      if (!marked && !sanitizer && !byValgrind && !front.ends_with(' ')) continue;
      const auto added = front.substr(0, front.size() - (marked ? errorMark.size() : 0));
      // No tool ends its prefix with a digit. In "42==7==ERROR:" the number is output of the program.
      if (sanitizer && !added.empty() && !digitAt(added.size() - 1)) reportPrefix.emplace_back(added);
      line.remove_prefix(front.size());
      prefixed |= !front.empty();
      break;
    }
  }

  if (const auto* next = selectParser(opt.sanitizerType, parser, line); next != parser) {
    endBlocks(heldBlocks);
    parser = next;
  }

  const auto info = parser->inspect(line);
  currentPid = info.pid.value_or(currentPid);
  if (const auto open = openBlocks.find(currentPid);
      open != openBlocks.end() && (info.startsBlock ? !parser->isBlockIntro(open->second.lastPart(), line)
                                                    : parser->endsBefore(line, open->second.raw, info))) {
    // GitHub keeps an annotation as "##[error]HEADLINE", and its entry follows. CI services also mark lines
    // of the log itself in this way.
    if (open->second.annotation && info.startsBlock && !marked) {
      openBlocks.erase(open);
    } else {
      endBlock(currentPid, heldBlocks);
    }
  }
  noteThread(line);
  // Valgrind's PID prefix also identifies paragraphs with unfamiliar headlines.
  if (parser == &asanParser ? !info.startsBlock && !openBlocks.contains(currentPid) : !info.relevant && !info.endsBlock) {
    checkUnread(line);
    return;
  }
  if (info.relevant) {
    const std::string cleaned = opt.scrubRaw ? parser->cleanRaw(std::string(line)) : std::string(line);
    if (!trim_view(cleaned).empty()) {
      auto& open = openBlocks.try_emplace(currentPid, std::string{}, lineNumber).first->second;
      open.annotation = info.startsBlock && marked;
      if (info.startsBlock) open.lastHeadline = open.raw.size();
      validateBlockSize(open.raw.size() + cleaned.size() + 1);
      open.raw.append(cleaned).push_back('\n');
    }
  }
  if (info.endsBlock) {
    const auto open = openBlocks.find(currentPid);
    if (!info.relevant && open != openBlocks.end() && parser->mayContinue(open->second.lastPart())) {
      open->second.raw.push_back('\n'); // The empty line marks a block that waits for another paragraph.
    } else {
      endBlock(currentPid, heldBlocks);
    }
  }
}

// A line outside of a report. Without these messages the log would look like one without errors.
// A CI service can add the time in front of them.
void LogProcessor::checkUnread(std::string_view line) {
  if (line.ends_with('\r')) line.remove_suffix(1);
  std::string_view tool;
  bool notice = parsers::AsanParser::isNotice(line);
  constexpr std::string_view record = R"({"type":"record","raw":")";
  auto colon = line.find(": "sv);
  if ((line.ends_with('}') || line.ends_with(']')) && line.contains(record)) {
    tool = "vglog-filter --json";
    colon = line.npos;
  } else if (line.ends_with("</protocolversion>"sv)) { // A sentence can end with "<valgrindoutput>", the line above it.
    tool = "valgrind --xml=yes";
  }
  // For speed: one search finds all of these texts.
  for (; colon != line.npos; colon = line.find(": "sv, colon + 2)) {
    const auto front = line.substr(0, colon);
    const auto text = line.substr(colon + 2);
    auto start = line.npos; // of a message without the process number of a sanitizer
    if (text.starts_with("runtime error: "sv) && !front.empty() && front.back() >= '0' && front.back() <= '9') {
      tool = "UndefinedBehaviorSanitizer"; // behind FILE:LINE:COLUMN
    } else if (front.ends_with("Sanitizer"sv)) {
      const auto name = front.find_last_of(" :\r") + 1;
      const auto kind = front.substr(0, name);
      if (kind.ends_with("WARNING: "sv) || kind.ends_with("ERROR: "sv) || kind.ends_with("FATAL: "sv)) {
        // A warning of AddressSanitizer that opens no entry stands alone, so it is passed on as it is.
        if (!line.contains("WARNING: AddressSanitizer: "sv)) tool = front.substr(name);
      } else if (text.starts_with("ERROR: "sv) || text.starts_with("CHECK failed: "sv) || text.starts_with("failed to "sv) ||
                 text.starts_with("nested bug "sv)) {
        start = name; // a wrong option, a failed check, a missing suppression file or a crash of the sanitizer itself
      }
    } else if (front.ends_with("valgrind"sv)) {
      const auto before = front.substr(0, front.size() - 8);
      const auto word = trim_view(before);
      // "run-valgrind: 3 tests passed", "Found valgrind: /usr/bin/valgrind"
      if (before.ends_with('-') || before.ends_with('_') || (!word.empty() && word.back() >= 'a' && word.back() <= 'z')) continue;
      start = front.size() - 8;
    } else if (front.ends_with("Valgrind"sv) && text.starts_with("FATAL: "sv) && front.contains("--"sv)) {
      start = front.size() - 8; // "--30:0:libcfile Valgrind: FATAL: Private file creation failed."
    } else if (front.ends_with("-- WARNING"sv) && text.starts_with("unhandled "sv)) {
      // "--194-- WARNING: unhandled amd64-linux syscall: 1000" stands above the errors that can follow from it.
      const auto number = front.substr(0, front.size() - 10);
      const auto dashes = number.substr(0, number.find_last_not_of("0123456789:. ") + 1); // --time-stamp=yes
      if (dashes.size() == number.size() || !dashes.ends_with("--"sv)) continue;
      start = dashes.size() - 2;
    } else {
      continue;
    }
    if (start != line.npos) {
      notice = true;
      line.remove_prefix(start);
    }
    break;
  }
  // "Helgrind: hg_main.c:5411 (...): Assertion 'found' failed." stands above the stack of Valgrind itself,
  // "Memcheck: the 'impossible' happened:" and "Memcheck: mc_main.c:5623 (...): the 'impossible' happened." too,
  // "Omitting 3 more leak(s)." below the leaks that LSAN_OPTIONS=max_leaks=N lets through, the limit below
  // "Private file creation failed."
  if (line.ends_with('.') || line.ends_with(':')) {
    notice |= (line.ends_with("' failed."sv) && line.contains("): Assertion '"sv)) ||
              line.substr(0, line.size() - 1).ends_with(": the 'impossible' happened"sv) ||
              line.contains("The current file descriptor limit is "sv) || // For speed, the text begins with a rare letter.
              (line.ends_with(" more leak(s)."sv) && line.starts_with("Omitting "sv));
  }
  if (!tool.empty()) {
    if (std::exchange(warnedUnread, true)) return;
    endProgressLine();
    std::cerr << "Warning: Reports of " << tool << " are not read.\n";
  } else if (notice) {
    endProgressLine();
    std::cerr << line.substr(0, line.find('\r')) << '\n';
  }
}

// Valgrind names the thread of an error only when it changes, so lines above the marker count as well.
void LogProcessor::noteThread(std::string_view line) {
  // Most lines hold none of the texts that are looked for below.
  if (!line.starts_with("=="sv) || (!line.contains("hread ") && !line.contains("Using Valgrind-"))) return;
  const auto prefix = LogParser::splitPrefix(line).value_or(LogParser::Prefix{});
  if (const auto tid = prefix.standaloneThread()) {
    currentThreads.insert_or_assign(prefix.pid, *tid);
    return;
  }

  // The banner of a run, which starts on thread 1. In a container every run can have the same process number.
  if (line.contains("== Using Valgrind-")) {
    currentThreads.erase(prefix.pid);
    return;
  }

  // The headline of a DRD or Helgrind error names its thread: "Conflicting load by thread 3 at", "Thread #3 unlocked a".
  // The lines below it can name the other one of a race.
  std::string_view number;
  for (const auto tag : {"Conflicting load by thread "sv, "Conflicting store by thread "sv, "hread #"sv}) {
    if (const auto pos = line.find(tag); pos != line.npos) number = line.substr(pos + tag.size());
  }
  if (number.empty() || prefix.indent != 1 ||
      (openBlocks.contains(prefix.pid) && !valgrindParser.inspect(line).startsBlock)) return;

  int32_t tid = 0;
  const auto result = std::from_chars(number.data(), number.data() + number.size(), tid);
  if (result.ec == std::errc{} && tid > 0) {
    currentThreads.insert_or_assign(prefix.pid, tid);
  }
}

void LogProcessor::endBlock(int32_t pid, std::vector<RawBlock>* heldBlocks) {
  const auto open = openBlocks.find(pid);
  if (open == openBlocks.end()) {
    return;
  }

  std::optional<int32_t> tid;
  if (parser == &valgrindParser) {
    tid = currentThreads.try_emplace(pid, 1).first->second;
  }
  if (open->second.raw.ends_with("\n\n"sv)) open->second.raw.pop_back();
  RawBlock rb{std::move(open->second.raw), open->second.startLine, parser, pid, tid};
  openBlocks.erase(open);

  if (heldBlocks) {
    heldBlocks->push_back(std::move(rb));
  } else {
    submit(std::move(rb));
  }
}

void LogProcessor::endBlocks(std::vector<RawBlock>* heldBlocks) {
  std::vector<std::pair<std::size_t, int32_t>> starts;
  starts.reserve(openBlocks.size());
  for (const auto& [pid, open] : openBlocks) {
    starts.emplace_back(open.startLine, pid);
  }
  std::ranges::sort(starts);
  for (const auto& [startLine, pid] : starts) {
    if (maxErrorsReached()) {
      break;
    }
    endBlock(pid, heldBlocks);
  }
  clearCurrentState();
}

void LogProcessor::submit(RawBlock&& block) {
  if (!threadPool) {
    ProcessedResult res = processBlock(std::move(block));
    finalizeResult(res);
    return;
  }

  auto result = threadPool->enqueue([this, b = std::move(block)]() mutable {
    return processBlock(std::move(b));
  });
  pendingResults.push_back({std::move(result), stats.linesRead, stats.bytesProcessed});
  // Take the oldest result first to preserve serial output. The per-worker limit bounds memory use.
  while (pendingResults.size() > MAX_PENDING_PER_JOB * opt.jobs) {
    consumeNext();
  }
}

void LogProcessor::consumeNext() {
  auto oldest = std::move(pendingResults.front());
  pendingResults.pop_front();
  try {
    ProcessedResult res = oldest.result.get();
    finalizeResult(res);
  } catch (...) {
    // The tasks that still run may still be reading the filter.
    for (const auto& pending : pendingResults) pending.result.wait();
    pendingResults.clear();
    stats.linesRead = oldest.linesRead; // a serial run reads no further than this
    stats.bytesProcessed = oldest.bytesProcessed;
    throw;
  }
}

void LogProcessor::drain() {
  while (!pendingResults.empty()) {
    consumeNext();
  }
}

void LogProcessor::clearCurrentState() noexcept {
  openBlocks.clear();
  currentPid = 0;
}

bool LogProcessor::isMarker(std::string_view line) const {
  return !isJsonRecord(line) && std::ranges::any_of(opt.markers, [&](const auto& marker) {
    return line.find(marker) != std::string_view::npos;
  });
}

void LogProcessor::reloadConfig() {
  endProgressLine(); // a faulty rule gives a warning too
  try {
    Options fresh;
    fresh.configFile = opt.configFile;
    fresh.filter = opt.cliFilter;
    ConfigLoader::load(fresh);
    filter = LogFilter(fresh.filter);
  } catch (const std::exception& e) {
    std::cerr << "Warning: Config reload failed, keeping the current filters: " << e.what() << "\n";
  }
}

LogProcessor::ProcessedResult LogProcessor::processBlock(RawBlock&& block) const {
  ProcessedResult res;
  try {
    LogEntry& entry = res.entry;
    entry = block.parser->parseBlock(block.content);
    if (entry.pid == 0) {
      entry.pid = block.pid;
    }
    // Banners and summaries belong to the whole process, a repeated error to the thread of the error.
    const bool error = entry.isError();
    if (!entry.tid && (error || entry.isRepeated())) {
      entry.tid = block.tid;
    }

    if (opt.strictMode && (entry.pid == 0 || entry.errorType.empty())) {
      throw std::runtime_error("Strict mode requires an error type and a nonzero PID (entry starts at line " +
                               std::to_string(block.startLine) + ")");
    }
    res.kept = filter.shouldKeep(entry);
    if (!res.kept || !error || !needsSignatures) return res;

    // With --verbose the lines still have their addresses and "at"/"by", which differ between duplicates.
    const auto signatureLine = [this, &block](const std::string& line) {
      return block.parser->scrubLine(opt.scrubRaw ? line : block.parser->cleanRaw(line));
    };
    // With -v the headline still holds its addresses, for example "overlap in memcpy(0x4a2b040, 0x4a2b044, 8)".
    std::string signature = (opt.scrubRaw ? entry.kind() : Str(trim_view(block.parser->cleanRaw(entry.kind())))) + '\n';
    const LogEntry::StackFrame* caller = nullptr;
    if (const auto* first = opt.depth > 0 ? entry.getPrimaryFrame(&caller) : nullptr) {
      entry.primaryIndex = static_cast<size_t>(first - entry.stackFrames.data());
      int left = opt.depth;
      const auto* last = first;
      for (const auto& frame : std::span(first, std::to_address(entry.firstStack().end()))) {
        last = &frame;
        signature.append(signatureLine(frame.raw)).push_back('\n');
        // Valgrind cannot always name an inlined function, above all after gcc -flto. Its caller tells the errors apart.
        if (frame.function != "UnknownInlinedFun" && --left == 0) break;
      }
      // Valgrind calls every inlined lambda "operator()". What called it tells two of them apart, above all the template
      // argument of a class that runs one: "Task<main::{lambda()#2}>::run()". The frames of a sanitizer keep their lines.
      if (caller && first->function.starts_with("operator()") && !first->raw.starts_with("    #")) {
        const auto& name = caller->function;
        if (name.starts_with("std::") || name.contains("{lambda") || name.contains("::$_")) signature.append(name).push_back('\n');
        else if (caller > last) signature.append(signatureLine(caller->raw)).push_back('\n');
      }
    } else {
      for (const auto& traceLine : entry.stackTrace) {
        signature.append(signatureLine(traceLine)).push_back('\n');
      }
    }
    entry.signature = withoutChangingParts(std::move(signature));
  } catch (const std::exception& e) {
    if (opt.strictMode)
      throw;
    res.error = true;
    res.errorMessage = e.what();
  }

  return res;
}

// Valgrind writes "Thread 2:" only above the first of several errors of a thread. When that one is left out, the
// line moves to the next error, which would seem to belong to another thread otherwise.
void LogProcessor::moveThreadLine(LogEntry& entry, bool written) {
  const auto end = entry.rawContent.find('\n') + 1;
  auto& line = threadLines[entry.pid];
  if (LogParser::extractTid(std::string_view(entry.rawContent).substr(0, end))) {
    line = written ? std::string{} : entry.rawContent.substr(0, end);
  } else if (written && !line.empty() && LogParser::extractTid(line) == entry.tid) {
    entry.rawContent.insert(0, line);
    line.clear();
  }
}

// True for the first error of its kind at its place.
bool LogProcessor::count(const LogEntry& entry) {
  const auto [signature, isUnique] = seen.try_emplace(entry.signature, seen.size());
  if (isUnique) {
      stats.uniqueBlocks++;
      // The first line is the kind of the error without addresses, also with -v.
      stats.errorCounts[entry.signature.substr(0, entry.signature.find('\n'))]++;
  }
  // An error counts for every process and every thread that has it, not only for the first one.
  if (entry.pid != 0 && seenByPid.emplace(entry.pid, signature->second).second) {
      stats.errorCountsByPid[entry.pid]++;
  }
  if (entry.tid && seenByTid.emplace(*entry.tid, signature->second).second) {
      stats.errorCountsByTid[*entry.tid]++;
  }
  return isUnique;
}

void LogProcessor::finalizeResult(ProcessedResult& res) {
  if (maxErrorsReached()) {
    return;
  }

  if (!res.error && !res.entry.isError()) {
    if (res.entry.rawContent.contains("== Using Valgrind-")) threadLines.erase(res.entry.pid); // a new run
    const std::string_view kind = res.entry.errorType;
    const bool shown = res.kept && !opt.jsonOutput && opt.diffBaseline.empty();
    // Valgrind ends without running the program, for example after a mistake in a suppression file, or it leaves out
    // the errors that follow. The other outputs list only errors, so they would look complete.
    if (kind.starts_with("FATAL: "sv) ||
        (!shown && filter.keepsProcess(res.entry) &&
         (kind.ends_with(" errors detected.  I'm not reporting any more."sv) ||
          kind.starts_with("Valgrind's memory management: out of memory"sv)))) {
      std::erase(res.entry.rawContent, '\r'); // GitHub would read a command behind it
      endProgressLine();
      std::cerr << res.entry.rawContent;
    } else if (res.kept) {
      writer.writeRaw(res.entry.rawContent);
    }
    return;
  }
  stats.blocksFound++;

  if (res.error) {
    endProgressLine();
    std::cerr << "Warning: Skipping an entry that could not be processed: " << res.errorMessage << "\n";
    stats.parseErrors++;
    return;
  }
  
  if (!res.kept) {
      moveThreadLine(res.entry, false);
      stats.filteredCount++;
      return;
  }
  
  const bool written = !needsSignatures || count(res.entry) || !opt.uniqueOutput;
  moveThreadLine(res.entry, written);
  if (written) {
    if (opt.contextLines > 0) {
      if (const auto* frame = res.entry.getPrimaryFrame()) {
        const auto [file, line] = frame->fileAndLine();
        int lineNum = 0;
        if (std::from_chars(line.data(), line.data() + line.size(), lineNum).ec == std::errc{} && lineNum > 0) {
          res.entry.sourceContext = sourceLoader.loadContext(std::string(file), lineNum, opt.contextLines);
          res.entry.errorLine = static_cast<size_t>(std::min(lineNum - 1, opt.contextLines)); // fewer lines above it at the top
        }
      }
    }
    writer.writeEntry(res.entry);
    ++writtenEntries;
  }
}

