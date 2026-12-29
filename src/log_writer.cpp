// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "log_writer.h"
#include "file_utils.h"
#include "json/simple_json_builder.h"
#include "log_parser.h"
#include "path_validation.h"
#include "source_loader.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string_view>
#include <unistd.h> // for isatty

namespace {
constexpr size_t MB_IN_BYTES = 1024 * 1024;
constexpr size_t TEXT_BUFFER_RESERVE = 128;
constexpr size_t MAX_ANNOTATION_MESSAGE_LEN = 200;

// ANSI Colors
constexpr auto red = "\033[31m";
constexpr auto green = "\033[32m";
constexpr auto reset = "\033[0m";

// The workflow commands of GitHub need these characters escaped, two of them only in properties.
void appendGitHubEscaped(std::string& out, std::string_view text, bool isProperty) {
  for (const char c : text) {
    switch (c) {
    case '%': out += "%25"; break;
    case '\r': out += "%0D"; break;
    case '\n': out += "%0A"; break;
    case ':': out += isProperty ? "%3A" : ":"; break;
    case ',': out += isProperty ? "%2C" : ","; break;
    default: out += c;
    }
  }
}

std::string formatJson(const LogEntry& entry, bool detailed) {
  json::Builder b;
  b.add("type", "record");
  b.add("raw", entry.rawContent);
  b.add("signature", entry.signature);

  if (detailed) {
      if (!entry.errorType.empty()) b.add("errorType", entry.errorType);
      if (entry.pid != 0) b.add("pid", entry.pid);
      if (entry.tid.has_value()) b.add("tid", *entry.tid);
      if (entry.timestamp.has_value()) b.add("timestamp", *entry.timestamp);
      
      if (!entry.stackTrace.empty()) {
          b.startArray("stackTrace");
          for (const auto& line : entry.stackTrace) {
              b.addElement(line);
          }
          b.endArray();
      }
      
      if (!entry.stackFrames.empty()) {
          b.startArray("frames");
          for (const auto& frame : entry.stackFrames) {
              b.startObject(); // Anonymous object
              b.add("address", frame.address);
              if (!frame.function.empty()) b.add("function", frame.function);
              if (!frame.location.empty()) b.add("location", frame.location);
              b.endObject();
          }
          b.endArray();
      }
      
      if (!entry.sourceContext.empty()) {
          b.startArray("sourceContext");
          for (const auto& c : entry.sourceContext) b.addElement(c);
          b.endArray();
      }
  }
  return b.str();
}
} // namespace

LogWriter::LogWriter(const Options& options)
    : opt(options), useColor(opt.colorMode == ColorMode::Always ||
                             (opt.colorMode == ColorMode::Auto && opt.outputFile.empty() && isatty(STDOUT_FILENO))) {
  if (!opt.outputFile.empty()) openFile();
  if (opt.jsonArray) put("[");
}

LogWriter::~LogWriter() {
  if (opt.jsonArray && outFp && !writeFailed && (std::fputc(']', outFp) == EOF || std::fflush(outFp) != 0)) {
    recordOutputFailure(opt.outputFile.empty() ? "standard output" : opt.outputFile);
  }
}

void LogWriter::openFile() {
  file = FileHandle(path_validation::safe_fopen(opt.outputFile, "w"), {opt.outputFile});
  outFp = file.get();
}

void LogWriter::rotate() {
  // Close current file before shifting backups so its contents stay intact if rename fails.
  if (opt.jsonArray) put("]");
  outFp = nullptr;
  if (std::fclose(file.release()) != 0) {
    throw std::runtime_error("Could not write to " + opt.outputFile + ": " + std::strerror(errno));
  }

  namespace fs = std::filesystem;
  std::error_code ec;
  for (size_t i = opt.rotation.rotateBackups; i > 0; --i) {
    const std::string old_name = i == 1 ? opt.outputFile : opt.outputFile + "." + std::to_string(i - 1);
    const std::string new_name = opt.outputFile + "." + std::to_string(i);
    fs::rename(old_name, new_name, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
      throw std::runtime_error("Could not rename '" + old_name + "' to '" + new_name + "': " + ec.message());
    }
  }

  openFile();
  if (opt.jsonArray) {
    isFirstEntry = true;
    put("[");
  }
}

void LogWriter::write(std::string_view text) {
  if (opt.rotation.rotateSizeMb > 0 && outFp && !opt.outputFile.empty()) {
    const long pos = std::ftell(outFp);
    const size_t closing = opt.jsonArray ? 1 : 0; // the ']' that is still to come
    // 4096 MB in bytes do not fit into the size_t of a 32-bit system.
    if (pos > static_cast<long>(closing) &&
        (static_cast<size_t>(pos) + text.size() + closing - 1) / MB_IN_BYTES >= opt.rotation.rotateSizeMb) {
      rotate();
      if (opt.jsonArray && text.starts_with(',')) text.remove_prefix(1); // the ',' in front of a further entry
    }
  }
  put(text);
}

void LogWriter::put(std::string_view text) {
  if (!outFp) {
    throw std::runtime_error("Could not write to " + opt.outputFile + " after its failed rotation");
  }
  endProgressLine(outFp);
  if (std::fwrite(text.data(), 1, text.size(), outFp) != text.size() || std::fflush(outFp) != 0) {
    const std::string reason = std::strerror(errno);
    writeFailed = true;
    throw std::runtime_error("Could not write to " +
                             (opt.outputFile.empty() ? "the standard output" : opt.outputFile) + ": " + reason);
  }
}

// GitHub's runner takes "::" at the start of a line for a command. A '\r' ends a line there as well,
// and blanks in front do not count, also those outside of ASCII.
void LogWriter::appendText(std::string& out, std::string_view text) const {
  if (!opt.githubActions || !text.contains("::")) {
    out += text;
    return;
  }
  bool atStart = true;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (atStart && text.substr(i).starts_with("::")) out += '|';
    out += c;
    atStart = c == '\n' || c == '\r' || (atStart && (c <= ' ' || c > '~'));
  }
}

void LogWriter::writeEntry(const LogEntry& entry) {
  if (opt.jsonOutput) {
    auto json = formatJson(entry, opt.detailedJson);
    if (!opt.jsonArray) json += '\n';
    else if (!isFirstEntry) json.insert(json.begin(), ',');
    write(json);
    isFirstEntry = false;
    return;
  }

  std::string out;
  out.reserve(entry.rawContent.size() + TEXT_BUFFER_RESERVE);

  const std::string_view raw = entry.rawContent;
  size_t headlineStart = 0;
  if (opt.githubActions || useColor) {
    // A thread line stands above the headline; without a second line npos + 1 is 0.
    const auto end = raw.find('\n');
    if (LogParser::extractTid(raw.substr(0, end))) headlineStart = end + 1;
  }

  // GitHub Actions Annotation
  if (opt.githubActions && entry.isError()) {
    out += "::error ";
    if (const auto* frame = entry.getPrimaryFrame()) {
      const auto [name, line] = frame->fileAndLine();
      if (!name.empty() && !line.empty()) {
        out += "file=";
        appendGitHubEscaped(out, fromTopFolder(name), true); // GitHub resolves no ".."
        out += ",line=";
        appendGitHubEscaped(out, line, true);
        out += ',';
      }
    }
    out += "title=";
    appendGitHubEscaped(out, entry.errorType, true);
    out += "::";
    auto message = raw.substr(headlineStart);
    message = message.substr(0, message.find('\n'));
    if (message.ends_with('\r')) message.remove_suffix(1);
    auto length = std::min(message.size(), MAX_ANNOTATION_MESSAGE_LEN);
    while (length > 0 && length < message.size() && (message[length] & 0xC0) == 0x80) --length; // no half letter
    appendGitHubEscaped(out, message.substr(0, length), false);
    out += '\n';
  }

  if (useColor) {
    auto frame = entry.stackFrames.begin();
    for (size_t start = 0; start < raw.size();) {
      const auto line = raw.substr(start, raw.find('\n', start) - start);
      const char* color = nullptr;
      if (start == headlineStart) {
        color = entry.getSeverity() == LogEntry::Severity::Unknown ? nullptr : red;
      } else {
        while (frame != entry.stackFrames.end() && frame->raw.empty()) {
          ++frame;
        }
        auto text = line;
        if (text.ends_with('\r')) text.remove_suffix(1);
        if (frame != entry.stackFrames.end() && text.ends_with(frame->raw)) {
          color = green;
          ++frame;
        }
      }
      if (color) out += color;
      appendText(out, line);
      if (color) out += reset;
      out += '\n';
      start += line.size() + 1;
    }
  } else {
    appendText(out, raw);
  }

  if (!entry.sourceContext.empty()) {
    out += "  > Context:\n";
    for (const auto& line : entry.markedContext()) {
      out += "  ";
      appendText(out, line);
      out += '\n';
    }
  }

  out += '\n';
  write(out);
}

void LogWriter::writeRaw(const std::string& content) {
  if (opt.jsonOutput) return;
  std::string out;
  out.reserve(content.size() + 1);
  appendText(out, content);
  out += '\n';
  write(out);
}
