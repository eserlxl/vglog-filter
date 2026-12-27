// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "file_utils.h"
#include "path_validation.h"
#include "signal_handler.h"
#include "socket_utils.h"

#include <algorithm>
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
#include <utility>
#include <sys/resource.h> // Linux
#include <unistd.h>
#include <vector>

namespace {

constexpr std::size_t KB_TO_BYTES = 1024;
constexpr std::size_t MB_TO_BYTES = 1024 * KB_TO_BYTES;
constexpr std::size_t INITIAL_LINE_CAPACITY = 1024;
constexpr std::size_t MAX_LINES = 1'000'000;

void validateLineCount(std::size_t n) {
  if (n > MAX_LINES) {
    throw std::runtime_error("Too many lines (max " + std::to_string(MAX_LINES) + ")");
  }
}

} // namespace


void reportProgress(std::size_t bytesProcessed, std::size_t totalBytes,
                    std::string_view filename, bool isLast) {
  const auto processedMb = bytesProcessed / MB_TO_BYTES;
  if (totalBytes == 0) {
    std::fprintf(stderr, "\rProcessing %.*s: %zu MB", static_cast<int>(filename.size()),
                 filename.data(), processedMb);
  } else {
    std::fprintf(stderr, "\rProcessing %.*s: %zu%% (%zu/%zu MB)", static_cast<int>(filename.size()),
                 filename.data(), bytesProcessed * 100 / totalBytes,
                 processedMb, totalBytes / MB_TO_BYTES);
  }
  if (isLast)
    std::fputc('\n', stderr);
}

void reportMemoryUsage(std::string_view operation) {
  std::size_t mb = 0;
#if defined(__linux__)
  constexpr std::size_t KB_PER_MB = 1024;
  rusage u{};
  if (getrusage(RUSAGE_SELF, &u) == 0) {
    mb = static_cast<std::size_t>(u.ru_maxrss) / KB_PER_MB;
  }
#endif
  if (mb > 0) {
    std::fprintf(stderr, "Memory usage during %.*s for all_inputs: %zu MB\n",
                 static_cast<int>(operation.size()), operation.data(), mb);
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

class PipeStreamBuf : public std::streambuf {
public:
  PipeStreamBuf(FILE* fp, int (*close)(FILE*)) : fp_(fp), close_(close), buffer_(kPipeBufferSize) {
      // Basic buffering
  }

  ~PipeStreamBuf() override {
    if (fp_) {
      close_(fp_);
    }
  }

protected:
  int_type underflow() override {
    if (gptr() < egptr()) {
      return traits_type::to_int_type(*gptr());
    }
    if (!fp_) {
      return traits_type::eof();
    }
    ssize_t n;
    do {
      // A short message on a live connection must reach -k without waiting for a full buffer or EOF.
      n = ::read(::fileno(fp_), buffer_.data(), buffer_.size());
    } while (n < 0 && errno == EINTR && !signalHandler::isStopRequested());
    if (n <= 0) {
      const bool closeFailed = close_(std::exchange(fp_, nullptr)) != 0;
      if (n < 0 || closeFailed) {
        throw std::runtime_error("read failed"); // the stream turns this into badbit
      }
      return traits_type::eof();
    }
    setg(buffer_.data(), buffer_.data(), buffer_.data() + n);
    return traits_type::to_int_type(*gptr());
  }

private:
  FILE* fp_;
  int (*close_)(FILE*);
  std::vector<char> buffer_;
};

class PipeStream : public std::istream {
public:
  explicit PipeStream(FILE* fp, int (*close)(FILE*) = pclose) : std::istream(nullptr), buf_(fp, close) {
    rdbuf(&buf_);
  }
private:
  PipeStreamBuf buf_;
};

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
  // Ctrl+C reaches a compressor as well, but it has to go on until this program has written the rest.
  // It inherits the signals that are blocked here.
  std::optional<CompressorGuard> guard;
  if (*mode == 'w') guard.emplace();
  FILE* fp = popen(cmd.c_str(), mode);
  if (!fp) {
    throw std::runtime_error("Failed to open pipe for " + path);
  }
  return fp;
}

} // namespace

std::unique_ptr<std::istream> openInputFile(const std::string& path) {
  if (path.starts_with("tcp://")) {
    return std::make_unique<PipeStream>(socket_utils::openTcp(path), std::fclose);
  }
  if (path.ends_with(".gz")) {
    return std::make_unique<PipeStream>(openPipe("gzip -dc < " + shellQuote(path), "r", path));
  }
  if (path.ends_with(".zst")) {
    return std::make_unique<PipeStream>(openPipe("zstd -dc < " + shellQuote(path), "r", path));
  }
  // After a signal std::ifstream goes on waiting, so Ctrl+C could not end the wait for a named pipe.
  if (std::error_code ec; std::filesystem::is_fifo(path, ec)) {
    return std::make_unique<PipeStream>(path_validation::safe_fopen(path, "r"), std::fclose);
  }
  return std::make_unique<std::ifstream>(path_validation::safe_ifstream(path));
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

void OutputCloser::operator()(std::ostream* out) const noexcept {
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
