// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "file_utils.h"
#include "log_processor.h"
#include "path_validation.h"
#include "socket_utils.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <sys/resource.h> // Linux
#include <sys/stat.h>
#include <vector>

namespace {

constexpr std::size_t KB_TO_BYTES = 1024;
constexpr std::size_t MB_TO_BYTES = 1024 * KB_TO_BYTES;
constexpr std::size_t TB_TO_BYTES = 1024ULL * 1024ULL * 1024ULL * 1024ULL; // 1 TB
constexpr std::size_t MAX_FILE_SIZE_BYTES = TB_TO_BYTES; 
constexpr std::size_t INITIAL_LINE_CAPACITY = 1024;
constexpr std::size_t MAX_LINES = 1'000'000;
constexpr int PCT_MULTIPLIER = 100;

[[nodiscard]] std::string toMb(std::size_t bytes) {
  return std::to_string(bytes / MB_TO_BYTES);
}

[[nodiscard]] std::string pct(std::size_t done, std::size_t total) {
  if (total == 0)
    return "0";
  return std::to_string(static_cast<int>((done * PCT_MULTIPLIER) / total));
}

void validateFileSize(std::size_t s) {
  if (s > MAX_FILE_SIZE_BYTES) {
    throw std::runtime_error("File too large (max " + toMb(MAX_FILE_SIZE_BYTES) + " MB)");
  }
}
void validateLineCount(std::size_t n) {
  if (n > MAX_LINES) {
    throw std::runtime_error("Too many lines (max " + std::to_string(MAX_LINES) + ")");
  }
}

} // namespace


std::string createErrorMessage(std::string_view operation, std::string_view filename,
                                 std::string_view details) noexcept {
  std::string m = "Error during ";
  m.append(operation);
  if (!filename.empty()) {
    m.append(" for file '").append(filename).append("'");
  }
  if (!details.empty()) {
    m.append(": ").append(details);
  }
  return m;
}

void reportProgress(std::size_t bytesProcessed, std::size_t totalBytes,
                     std::string_view filename) {
  if (totalBytes == 0 || bytesProcessed > totalBytes)
    return;
  std::fprintf(stderr, "\rProcessing %.*s: %s%% (%s/%s MB)", static_cast<int>(filename.size()),
               filename.data(), pct(bytesProcessed, totalBytes).c_str(),
               toMb(bytesProcessed).c_str(), toMb(totalBytes).c_str());
  if (bytesProcessed >= totalBytes)
    std::fputc('\n', stderr);
}

constexpr std::size_t KB_PER_MB = 1024;

std::size_t getMemoryUsageMb() noexcept {
#if defined(__linux__)
  rusage u{};
  if (getrusage(RUSAGE_SELF, &u) == 0) {
    return static_cast<std::size_t>(u.ru_maxrss) / KB_PER_MB; // KB -> MB
  }
#endif
  return 0;
}

void reportMemoryUsage(std::string_view operation, std::string_view filename) {
  const auto mb = getMemoryUsageMb();
  if (mb > 0) {
    if (!filename.empty()) {
      std::fprintf(stderr, "Memory usage during %.*s for %.*s: %zu MB\n",
                   static_cast<int>(operation.size()), operation.data(),
                   static_cast<int>(filename.size()), filename.data(), mb);
    } else {
      std::fprintf(stderr, "Memory usage during %.*s: %zu MB\n", static_cast<int>(operation.size()),
                   operation.data(), mb);
    }
  }
}

std::vector<std::string> readFileLines(std::string_view fname) {
  if (fname.empty())
    throw std::invalid_argument("Filename cannot be empty");

  auto ifs = path_validation::safe_ifstream(fname);
  ifs.exceptions(std::ios::badbit); // keep it cheap; avoid throw on eof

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

std::string readFileContent(std::string_view fname) {
  if (fname.empty())
    throw std::invalid_argument("Filename cannot be empty");

  auto ifs = path_validation::safe_ifstream(fname);
  ifs.exceptions(std::ios::badbit);

  std::string content;
  // Pre-allocate if size known
  try {
      ifs.seekg(0, std::ios::end);
      auto sz = ifs.tellg();
      if (sz > 0) {
        content.resize(static_cast<std::size_t>(sz));
        ifs.seekg(0, std::ios::beg);
        ifs.read(content.data(), sz);
      }
  } catch(...) {}
  return content;
}

bool isLargeFile(std::string_view fname) {
  if (fname.empty())
    return false;
  try {
    const auto p = path_validation::validate_and_canonicalize(fname);
    // Prefer POSIX stat to avoid libstdc++ filesystem heavy code paths under MSan
    struct stat st{};
    if (::stat(p.c_str(), &st) != 0)
      return false;
    const auto s = static_cast<std::uintmax_t>(st.st_size);
    validateFileSize(static_cast<std::size_t>(s));
    return s >= static_cast<std::uintmax_t>(LARGE_FILE_THRESHOLD_MB) * MB_TO_BYTES;
  } catch (...) {
    return false;
  }
}

void processFileStream(std::string_view fname, const Options& opt) {
  if (fname.empty())
    throw std::invalid_argument("Filename cannot be empty");
  LogProcessor processor(opt);
  // Prefer C stdio path to avoid libstdc++ internal locale/stream interactions with MSan
  FileHandle fh(fname.data(), "r");
  processor.processStreamCFile(fh.get());
}

// ---- FileHandle Implementation ----

FileHandle::FileHandle(const char* filename, const char* mode) {
  fp = path_validation::safe_fopen(filename, mode);
  if (!fp) {
    // safe_fopen might throw, but if it returned null without throw (unlikely given design), we check here.
    // Actually safe_fopen throws on error, so fp is valid here.
  }
}

FileHandle::~FileHandle() {
  if (fp) {
    std::fclose(fp);
  }
}

FileHandle::FileHandle(FileHandle&& other) noexcept : fp(other.fp) {
  other.fp = nullptr;
}

FileHandle& FileHandle::operator=(FileHandle&& other) noexcept {
  if (this != &other) {
    if (fp)
      std::fclose(fp);
    fp = other.fp;
    other.fp = nullptr;
  }
  return *this;
}

std::FILE* FileHandle::get() const noexcept {
  return fp;
}

FileHandle::operator bool() const noexcept {
  return fp != nullptr;
}

std::size_t getFileSizeBytes(std::string_view fname) {
  if (fname.empty())
    return 0;
  try {
    const auto p = path_validation::validate_and_canonicalize(fname);
    struct stat st{};
    if (::stat(p.c_str(), &st) != 0)
      return 0;
    return static_cast<std::size_t>(st.st_size);
  } catch (...) {
    return 0;
  }
}

// ---- Pipe / Compression Support ----

namespace {

constexpr size_t kPipeBufferSize = 8192;
std::atomic_bool g_compressedOutputFailed{false};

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
    const size_t n = std::fread(buffer_.data(), 1, buffer_.size(), fp_);
    if (n == 0) {
      const bool readFailed = std::ferror(fp_) != 0;
      const bool closeFailed = close_(std::exchange(fp_, nullptr)) != 0;
      if (readFailed || closeFailed) {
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

class PipeOutStreamBuf : public std::streambuf {
public:
  explicit PipeOutStreamBuf(FILE* fp) : fp_(fp), buffer_(kPipeBufferSize) {
      setp(buffer_.data(), buffer_.data() + buffer_.size() - 1); // overflow() needs the last byte
  }

  ~PipeOutStreamBuf() override {
    const bool writeFailed = sync() != 0;
    if (pclose(fp_) != 0 || writeFailed) {
      g_compressedOutputFailed = true;
    }
  }

protected:
  int_type overflow(int_type ch) override {
      if (ch != traits_type::eof()) {
          *pptr() = static_cast<char>(ch);
          pbump(1);
          if (flush_buffer() == traits_type::eof()) {
              return traits_type::eof();
          }
          return ch;
      }
      return traits_type::eof();
  }

  int sync() override {
      return (flush_buffer() == traits_type::eof()) ? -1 : 0;
  }

private:
  int flush_buffer() {
      const size_t n = pptr() - pbase();
      if (n > 0) {
          if (std::fwrite(pbase(), 1, n, fp_) != n) {
              return traits_type::eof();
          }
          pbump(-static_cast<int>(n));
      }
      return 0;
  }

  FILE* fp_;
  std::vector<char> buffer_;
};

class PipeOutStream : public std::ostream {
public:
  explicit PipeOutStream(FILE* fp) : std::ostream(nullptr), buf_(fp) {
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
  if (path.length() > 3 && path.ends_with(".gz")) {
    return std::make_unique<PipeStream>(openPipe("gzip -dc < " + shellQuote(path), "r", path));
  }
  if (path.length() > 4 && path.ends_with(".zst")) {
    return std::make_unique<PipeStream>(openPipe("zstd -dc < " + shellQuote(path), "r", path));
  }
  return std::make_unique<std::ifstream>(path_validation::safe_ifstream(path));
}

bool compressedOutputFailed() {
  return g_compressedOutputFailed;
}

std::unique_ptr<std::ostream> openOutputFile(const std::string& path) {
  auto file = std::make_unique<std::ofstream>(path);
  if (!*file) {
    throw std::runtime_error("Failed to open output file: " + path);
  }
  if (path.length() > 3 && path.ends_with(".gz")) {
    return std::make_unique<PipeOutStream>(openPipe("gzip > " + shellQuote(path), "w", path));
  }
  if (path.length() > 4 && path.ends_with(".zst")) {
    return std::make_unique<PipeOutStream>(openPipe("zstd -q > " + shellQuote(path), "w", path));
  }
  return file;
}
