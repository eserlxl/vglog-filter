// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "log_writer.h"
#include "file_utils.h"
#include "json_utils.h"
#include "json/simple_json_builder.h"
#include "log_processor.h"
#include "parsers/valgrind_parser.h"

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string_view>
#include <unistd.h> // for isatty

namespace {
constexpr size_t MB_IN_BYTES = 1024 * 1024;
constexpr size_t JSON_BUFFER_RESERVE = 128;
constexpr size_t MAX_ANNOTATION_MESSAGE_LEN = 200;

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
} // namespace

struct LogWriter::Impl {
  const Options& opt;
  std::FILE* out_fp{stdout};
  std::shared_ptr<void> file_handle_lifetime;
  bool isFirstEntry = true; // Iteration 2: State for array
  bool useColor = false;
  bool writeFailed = false;

  // ANSI Colors
  static constexpr auto red = "\033[31m";
  static constexpr auto green = "\033[32m";
  static constexpr auto yellow = "\033[33m";
  static constexpr auto blue = "\033[34m";
  static constexpr auto magenta = "\033[35m";
  static constexpr auto cyan = "\033[36m";
  static constexpr auto reset = "\033[0m";

  explicit Impl(const Options& options) : opt(options) {
    if (opt.colorMode == ColorMode::Always) useColor = true;
    else if (opt.colorMode == ColorMode::Never) useColor = false;
    else {
        // Auto: check isatty
        // We need to know if output is tty.
        // If outputFile is empty, we write to stdout (or out_fp provided?)
        // LogWriter default out_fp is stdout.
        if (opt.outputFile.empty()) {
            useColor = static_cast<bool>(isatty(fileno(stdout)));
        } else {
            useColor = false;
        }
    }

    if (!opt.outputFile.empty()) {
      open_file(opt.outputFile);
    }
    if (opt.jsonArray && out_fp) {
      write_data("[", 1);
    }
  }

  ~Impl() noexcept {
    if (opt.jsonArray && out_fp && !writeFailed) {
      if (std::fwrite("]", 1, 1, out_fp) != 1 || std::fflush(out_fp) != 0) {
        recordOutputFailure();
      }
    }
  }

  void open_file(const std::string& path) {
    auto fh = std::make_shared<FileHandle>(path.c_str(), "w");
    out_fp = fh->get();
    file_handle_lifetime = std::static_pointer_cast<void>(fh);
  }

  void rotate_log() {
    if (opt.outputFile.empty()) {
      return;
    }

    // Close current file before shifting backups so its contents stay intact if rename fails.
    if (opt.jsonArray && out_fp) {
      write_data("]", 1);
    }
    file_handle_lifetime.reset();
    out_fp = nullptr;

    namespace fs = std::filesystem;
    std::error_code ec;

    // Shift backups
    for (size_t i = opt.rotation.rotateBackups; i > 0; --i) {
      std::string old_name =
          (i == 1) ? opt.outputFile : (opt.outputFile + "." + std::to_string(i - 1));
      std::string new_name = opt.outputFile + "." + std::to_string(i);

      if (fs::exists(old_name, ec)) {
        fs::rename(old_name, new_name, ec);
        if (ec) {
          throw std::runtime_error("Could not rename '" + old_name + "' to '" + new_name +
                                   "': " + ec.message());
        }
      }
    }

    // Reopen
    open_file(opt.outputFile);
    if (opt.jsonArray && out_fp) {
      isFirstEntry = true; // Reset state for new file
      write_data("[", 1);
    }
  }

  void check_rotation(size_t additional_bytes) {
    if (opt.rotation.rotateSizeMb > 0 && out_fp && !opt.outputFile.empty()) {
      long pos = std::ftell(out_fp);
      if (pos > (opt.jsonArray ? 1L : 0L) &&
          static_cast<size_t>(pos) + additional_bytes > opt.rotation.rotateSizeMb * MB_IN_BYTES) {
        rotate_log();
      }
    }
  }

  void write_data(const void* data, size_t size) {
    if (!out_fp || size == 0) {
      return;
    }
    if (std::fwrite(data, 1, size, out_fp) != size) {
      throwWriteError();
    }
    flush();
  }

  void flush() {
    if (out_fp && std::fflush(out_fp) != 0) {
      throwWriteError();
    }
  }

  void appendLine(std::string& out, std::string_view line, const char* color = nullptr) const {
    const auto first = opt.githubActions ? line.find_first_not_of(" \t") : line.npos;
    const bool guard = first != line.npos && line.substr(first).starts_with("::");
    if (color) out += color;
    if (guard) {
      out.append(line.substr(0, first)).push_back('|');
      line.remove_prefix(first);
    }
    out += line;
    if (color) out += reset;
  }

  void appendText(std::string& out, std::string_view text) const {
    if (!opt.githubActions) {
      out += text;
      return;
    }
    while (!text.empty()) {
      const auto end = text.find('\n');
      const auto line = text.substr(0, end == text.npos ? text.size() : end + 1);
      appendLine(out, line);
      text.remove_prefix(line.size());
    }
  }

  // Called directly after a failed call, while errno still holds the reason.
  [[noreturn]] void throwWriteError() {
    const std::string reason = std::strerror(errno);
    writeFailed = true;
    throw std::runtime_error("Could not write to " +
                             (opt.outputFile.empty() ? "the standard output" : opt.outputFile) +
                             ": " + reason);
  }

  void format_json(const LogEntry& entry, std::string& buffer) const {
    json::Builder b;
    b.add("type", "record");
    b.add("raw", entry.rawContent);
    b.add("signature", entry.signature);

    if (opt.detailedJson) {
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
    buffer = b.str();
  }
};

LogWriter::LogWriter(const Options& options) : pImpl(std::make_unique<Impl>(options)) {}

LogWriter::~LogWriter() = default;

LogWriter::LogWriter(LogWriter&&) noexcept = default;
LogWriter& LogWriter::operator=(LogWriter&&) noexcept = default;

void LogWriter::writeEntry(const LogEntry& entry) {
  if (pImpl->opt.jsonOutput) {
    std::string json;
    json.reserve(entry.rawContent.size() + JSON_BUFFER_RESERVE); // heuristic
    pImpl->format_json(entry, json);

    if (pImpl->opt.jsonArray) {
      const size_t sepSize = pImpl->isFirstEntry ? 0 : 1;
      pImpl->check_rotation(sepSize + json.size() + 1); // +1 for closing ']'
      if (!pImpl->isFirstEntry) {
        json.insert(json.begin(), ',');
      }
      pImpl->write_data(json.data(), json.size());
      pImpl->isFirstEntry = false;
    } else {
      json += '\n';
      pImpl->check_rotation(json.size());
      pImpl->write_data(json.data(), json.size());
    }
    return;
  }

  std::string out;
  out.reserve(entry.rawContent.size() + JSON_BUFFER_RESERVE);

  const std::string_view raw = entry.rawContent;
  size_t headlineStart = 0;
  if (pImpl->opt.githubActions || pImpl->useColor) {
    static const parsers::ValgrindParser valgrind;
    // A thread line stands above the headline; without a second line npos + 1 is 0.
    const auto end = raw.find('\n');
    if (valgrind.extractTid(raw.substr(0, end))) headlineStart = end + 1;
  }

  // GitHub Actions Annotation
  if (pImpl->opt.githubActions && entry.isError()) {
    out += "::error ";
    bool hasProp = false;
    if (const auto* frame = entry.getPrimaryFrame()) {
      const auto [file, line] = frame->fileAndLine();
      if (!file.empty() && !line.empty()) {
        out += "file=";
        appendGitHubEscaped(out, file, true);
        out += ",line=";
        appendGitHubEscaped(out, line, true);
        hasProp = true;
      }
    }
    if (hasProp) {
      out += ',';
    }
    out += "title=";
    appendGitHubEscaped(out, entry.errorType, true);
    out += "::";
    auto message = raw.substr(headlineStart);
    message = message.substr(0, message.find('\n'));
    if (message.ends_with('\r')) message.remove_suffix(1);
    appendGitHubEscaped(out, message.substr(0, MAX_ANNOTATION_MESSAGE_LEN), false);
    out += '\n';
  }

  if (pImpl->useColor) {
    auto frame = entry.stackFrames.begin();
    for (size_t start = 0; start < raw.size();) {
      const auto line = raw.substr(start, raw.find('\n', start) - start);
      const char* color = nullptr;
      if (start == headlineStart) {
        color = entry.getSeverity() == LogEntry::Severity::Unknown ? nullptr : Impl::red;
      } else {
        while (frame != entry.stackFrames.end() && frame->raw.empty()) {
          ++frame;
        }
        auto text = line;
        if (text.ends_with('\r')) text.remove_suffix(1);
        if (frame != entry.stackFrames.end() && text.ends_with(frame->raw)) {
          color = Impl::green;
          ++frame;
        }
      }
      pImpl->appendLine(out, line, color);
      out += '\n';
      start += line.size() + 1;
    }
  } else {
    pImpl->appendText(out, raw);
  }

  if (!entry.sourceContext.empty()) {
    out += "  > Context:\n";
    for (const auto& line : entry.sourceContext) {
      out += "    ";
      pImpl->appendLine(out, line);
      out += '\n';
    }
  }

  out += '\n';
  pImpl->check_rotation(out.size());
  pImpl->write_data(out.data(), out.size());
}

void LogWriter::writeRaw(const std::string& content) {
  if (pImpl->opt.jsonOutput) {
    return;
  }
  std::string out;
  out.reserve(content.size() + 1);
  pImpl->appendText(out, content);
  out += '\n';
  pImpl->check_rotation(out.size());
  pImpl->write_data(out.data(), out.size());
}

void LogWriter::setUseColor(bool enable) {
  pImpl->useColor = enable;
}

#include "stats_printer.h"

void LogWriter::writeStatsJson(const struct LogStats& stats, const std::string& path) const {
  if (path.empty())
    return;
  FileHandle fh(path.c_str(), "w");
  if (!fh) {
    throw std::runtime_error("Failed to open statistics file: " + path);
  }
  StatsPrinter::print(stats, fh.get(), StatsPrinter::Format::Json, pImpl->opt.detailedStats);
  if (std::fflush(fh.get()) != 0 || std::ferror(fh.get())) {
    throw std::runtime_error("Failed to write statistics file: " + path);
  }
}

void LogWriter::writeStats(const struct LogStats& stats) {
  if (pImpl->opt.jsonOutput) {
     StatsPrinter::print(stats, pImpl->out_fp, StatsPrinter::Format::Json, pImpl->opt.detailedStats);
  } else {
    // If statsFormat set to JSON, use that.
    if (pImpl->opt.statsFormat == Options::StatsFormat::json) {
       StatsPrinter::print(stats, pImpl->out_fp, StatsPrinter::Format::Json, pImpl->opt.detailedStats);
    } else {
       StatsPrinter::print(stats, pImpl->out_fp, StatsPrinter::Format::Text, pImpl->opt.detailedStats);
    }
  }
}

void LogWriter::writeDiffSummary(const DiffEngine::DiffStats& stats) {
    std::string summary = "\n=== Diff Summary ===\n";
    summary += "New: " + std::to_string(stats.totalNew) + " (" + std::to_string(stats.regressionRate) + "%)\n";
    summary += "Fixed: " + std::to_string(stats.totalFixed) + " (" + std::to_string(stats.fixRate) + "%)\n";
    summary += "Common: " + std::to_string(stats.totalCommon) + "\n";
    pImpl->check_rotation(summary.size());
    pImpl->write_data(summary.data(), summary.size());
}

void LogWriter::flush() {
  pImpl->flush();
}
