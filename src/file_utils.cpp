// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "file_utils.h"
#include "path_validation.h"
#include "socket_utils.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/resource.h> // Linux
#include <unistd.h>
#include <vector>

namespace {

constexpr std::size_t KB_TO_BYTES = 1024;
constexpr std::size_t MB_TO_BYTES = 1024 * KB_TO_BYTES;
constexpr std::size_t INITIAL_LINE_CAPACITY = 1024;
constexpr std::size_t MAX_LINES = 1'000'000;

bool g_progressLineOpen = false; // on the terminal

void validateLineCount(std::size_t n) {
  if (n > MAX_LINES) {
    throw std::runtime_error("Too many lines (max " + std::to_string(MAX_LINES) + ")");
  }
}

} // namespace


void reportProgress(std::size_t bytesProcessed, std::size_t totalBytes,
                    std::string_view filename, bool isLast) {
  const bool terminal = isatty(STDERR_FILENO);
  if (terminal) std::fputc('\r', stderr);
  std::string name(filename);
  if (terminal && !isLast && name.size() > 47) { // the next report covers only one line of 80 columns
    auto start = name.size() - 38; // the last report is not cut and has to cover this one, so more goes than "..." needs
    while ((name[start] & 0xC0) == 0x80) ++start; // inside a letter
    name.replace(0, start, "...");
  }
  const auto processedMb = bytesProcessed / MB_TO_BYTES;
  if (totalBytes == 0) {
    std::fprintf(stderr, "Processing %s: %zu MB", name.c_str(), processedMb);
  } else {
    std::fprintf(stderr, "Processing %s: %llu%% (%zu/%zu MB)", name.c_str(),
                 bytesProcessed * 100ULL / totalBytes, // a size can have 32 bits
                 processedMb, totalBytes / MB_TO_BYTES);
  }
  g_progressLineOpen = terminal && !isLast;
  if (!g_progressLineOpen) std::fputc('\n', stderr);
}

void endProgressLine(std::FILE* next) {
  if (!g_progressLineOpen || !isatty(fileno(next))) return;
  g_progressLineOpen = false;
  std::fputc('\n', stderr);
}

void reportMemoryUsage(std::string_view operation, std::string_view input) {
  std::size_t mb = 0;
#if defined(__linux__)
  constexpr std::size_t KB_PER_MB = 1024;
  rusage u{};
  if (getrusage(RUSAGE_SELF, &u) == 0) {
    mb = static_cast<std::size_t>(u.ru_maxrss) / KB_PER_MB;
  }
#endif
  if (mb > 0) {
    std::fprintf(stderr, "Memory usage during %.*s for %.*s: %zu MB\n", static_cast<int>(operation.size()),
                 operation.data(), static_cast<int>(input.size()), input.data(), mb);
  }
}

std::vector<std::string> readFileLines(std::string_view fname) {
  auto ifs = path_validation::safe_ifstream(fname);

  std::vector<std::string> lines;
  lines.reserve(INITIAL_LINE_CAPACITY);

  std::string line;
  std::size_t count = 0;
  while (std::getline(ifs, line)) {
    validateLineCount(++count);
    if (line.ends_with('\r'))
      line.pop_back();
    if (line.find_first_not_of(" \t") != std::string::npos)
      lines.push_back(line);
  }
  return lines;
}

// ---- Pipe / Compression Support ----

namespace {

constexpr size_t kPipeBufferSize = 8192;
std::set<std::string> g_failedOutputs;

// Holds while this program starts a compressor or writes to one. A compressor that ends early must not end this
// program, which has other reports to finish. Ctrl+C has to wait, or it would interrupt the write and cut the report.
class CompressorGuard {
public:
  CompressorGuard() {
    sigset_t blocked;
    sigemptyset(&blocked);
    for (const int signal : {SIGHUP, SIGINT, SIGTERM}) sigaddset(&blocked, signal);
    sigprocmask(SIG_BLOCK, &blocked, &previousMask_);
  }
  ~CompressorGuard() {
    sigprocmask(SIG_SETMASK, &previousMask_, nullptr);
    std::signal(SIGPIPE, previousAction_);
  }

private:
  sigset_t previousMask_;
  void (*previousAction_)(int) = std::signal(SIGPIPE, SIG_IGN);
};

class PipeOutStreamBuf : public std::streambuf {
public:
  PipeOutStreamBuf(FILE* fp, const std::string& path) : fp_(fp), path_(path), buffer_(kPipeBufferSize) {
      setp(buffer_.data(), buffer_.data() + buffer_.size() - 1); // overflow() needs the last byte
  }

  ~PipeOutStreamBuf() override {
    const bool writeFailed = sync() != 0; // pclose() has nothing left to write
    if (pclose(fp_) != 0 || writeFailed) {
      recordOutputFailure(path_);
    }
  }

protected:
  int_type overflow(int_type ch) override {
      if (ch != traits_type::eof()) {
          *pptr() = static_cast<char>(ch);
          pbump(1);
          return sync() == 0 ? ch : traits_type::eof();
      }
      return traits_type::eof();
  }

  int sync() override {
      const CompressorGuard guard;
      const auto n = static_cast<size_t>(pptr() - pbase());
      pbump(-static_cast<int>(n)); // also when it fails: the bytes must not be written again
      return std::fwrite(pbase(), 1, n, fp_) == n && std::fflush(fp_) == 0 ? 0 : -1;
  }

private:
  FILE* fp_;
  std::string path_;
  std::vector<char> buffer_;
};

class PipeOutStream : public std::ostream {
public:
  PipeOutStream(FILE* fp, const std::string& path) : std::ostream(nullptr), buf_(fp, path) {
    rdbuf(&buf_);
  }
private:
  PipeOutStreamBuf buf_;
};

// Quotes a path as one shell word.
std::string shellQuote(const std::string& path) {
  std::string out = "'";
  for (char c : path) {
    if (c == '\'')
      out += "'\\''";
    else
      out += c;
  }
  return out + "'";
}

FILE* openPipe(const std::string& cmd, const char* mode, const std::string& path) {
  // Ctrl+C reaches a compressor as well, but it has to go on until this program has written the rest. It inherits the
  // signals that are blocked here. The shell in between can clear them, as dash does, so it also ignores the three.
  std::optional<CompressorGuard> guard;
  if (*mode == 'w') guard.emplace();
  FILE* fp = popen((*mode == 'w' ? "trap '' HUP INT TERM; " + cmd : cmd).c_str(), mode);
  if (!fp) {
    throw std::runtime_error("Failed to open pipe for " + path);
  }
  return fp;
}

} // namespace

InputPipe openInputPipe(const std::string& path) {
  if (path.starts_with("tcp://")) return {socket_utils::openTcp(path), std::fclose};
  if (path.ends_with(".gz")) return {openPipe("gzip -dc < " + shellQuote(path), "r", path), pclose};
  if (path.ends_with(".zst")) return {openPipe("zstd -dc < " + shellQuote(path), "r", path), pclose};
  // After a signal std::ifstream goes on waiting, so Ctrl+C could not end the wait for a named pipe.
  if (std::error_code ec; std::filesystem::is_fifo(path, ec)) return {path_validation::safe_fopen(path, "r"), std::fclose};
  return {nullptr, std::fclose};
}

const std::set<std::string>& failedOutputs() {
  return g_failedOutputs;
}

void recordOutputFailure(const std::string& name) noexcept {
  g_failedOutputs.insert(name);
}

void flushOutput(std::ostream& out, const std::string& name) noexcept {
  try {
    if (out.flush())
      return;
  } catch (...) {
  }
  recordOutputFailure(name);
}

void FileCloser::operator()(std::FILE* fp) const noexcept {
  if (std::fclose(fp) != 0) recordOutputFailure(path);
}

void OutputCloser::operator()(std::ostream* out) const noexcept {
  if (auto* file = dynamic_cast<std::ofstream*>(out)) file->close();
  flushOutput(*out, path);
  delete out;
}

OutputFile openOutputFile(const std::string& path) {
  if (path == "-") throw std::runtime_error("Cannot open '-' as a file"); // as for the main output
  auto file = std::make_unique<std::ofstream>(path);
  if (!*file) {
    throw std::runtime_error("Failed to open file: " + path + ": " + std::strerror(errno));
  }
  if (path.ends_with(".gz")) {
    return OutputFile(new PipeOutStream(openPipe("gzip > " + shellQuote(path), "w", path), path), {path});
  }
  if (path.ends_with(".zst")) {
    return OutputFile(new PipeOutStream(openPipe("zstd -q > " + shellQuote(path), "w", path), path), {path});
  }
  return OutputFile(file.release(), {path});
}
