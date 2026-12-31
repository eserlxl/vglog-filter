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
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <memory>
#include <spawn.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/resource.h> // Linux
#include <sys/wait.h>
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

struct Pipe {
  int fd;
  pid_t pid = -1;

  Pipe(const std::string& path, bool output);

  int finish() const {
    const bool failed = close(fd) != 0;
    int status = -1; // also without a child
    while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return failed || status != 0 ? -1 : 0;
  }
};

int startProgram(pid_t& pid, const char* const args[], int file, int childEnd, bool output) {
  posix_spawn_file_actions_t actions;
  int error = posix_spawn_file_actions_init(&actions);
  if (error) return error;
  // The file first: it is descriptor 0 when the program was started without a standard input.
  error = posix_spawn_file_actions_adddup2(&actions, file, output ? STDOUT_FILENO : STDIN_FILENO);
  if (!error) error = posix_spawn_file_actions_adddup2(&actions, childEnd, output ? STDIN_FILENO : STDOUT_FILENO);

  posix_spawnattr_t attr;
  if (!error) error = posix_spawnattr_init(&attr);
  if (!error) {
    // Ctrl+C reaches every program of the group. A compressor must still finish its report then. An unpacker must end, but only
    // if this program does: one that a script started with "&" ignores SIGINT, and SIGHUP can be a reload.
    sigset_t mask, defaults;
    sigprocmask(SIG_BLOCK, nullptr, &mask);
    sigemptyset(&defaults);
    struct sigaction reload{};
    sigaction(SIGHUP, nullptr, &reload);
    if (output || reload.sa_handler != SIG_DFL) sigaddset(&mask, SIGHUP);
    if (output) {
      for (const int signal : {SIGINT, SIGTERM, SIGPIPE}) sigaddset(&mask, signal);
    } else {
      sigdelset(&mask, SIGPIPE);
      sigaddset(&defaults, SIGPIPE);
    }
    error = posix_spawnattr_setsigmask(&attr, &mask);
    if (!error) error = posix_spawnattr_setsigdefault(&attr, &defaults);
    if (!error) error = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    if (!error) error = posix_spawnp(&pid, args[0], &actions, &attr, const_cast<char* const*>(args), environ);
    posix_spawnattr_destroy(&attr);
  }
  posix_spawn_file_actions_destroy(&actions);
  return error;
}

Pipe::Pipe(const std::string& path, bool output) {
  const int file = open(path.c_str(), O_CLOEXEC | (output ? O_WRONLY | O_CREAT | O_TRUNC : O_RDONLY), 0666);
  if (file < 0) {
    if (output) throw std::runtime_error("Failed to open file: " + path + ": " + std::strerror(errno));
    if (errno != EINTR) std::perror(path.c_str());
  }
  int ends[2];
  if (pipe2(ends, O_CLOEXEC) != 0) {
    if (file >= 0) close(file);
    throw std::runtime_error("Failed to open pipe for " + path);
  }
  fd = output ? ends[1] : ends[0];
  const int childEnd = output ? ends[0] : ends[1];
  if (file >= 0) {
    const bool gzip = path.ends_with(".gz");
    const char* compress = gzip ? nullptr : "-q";
    const char* args[] = {gzip ? "gzip" : "zstd", output ? compress : "-dc", nullptr};
    const int error = startProgram(pid, args, file, childEnd, output);
    close(file);
    if (error) {
      std::fprintf(stderr, "%s: %s\n", args[0], error == ENOENT ? "command not found" : std::strerror(error));
      pid = -1; // report the failure on close so other outputs can finish
    }
  }
  close(childEnd);
}

class PipeOutStreamBuf : public std::streambuf {
public:
  explicit PipeOutStreamBuf(const std::string& path) : path_(path), buffer_(kPipeBufferSize), pipe_(path, true) {
    setp(buffer_.data(), buffer_.data() + buffer_.size() - 1); // overflow() needs the last byte
  }

  ~PipeOutStreamBuf() override {
    const bool writeFailed = sync() != 0;
    if (pipe_.finish() != 0 || writeFailed) {
      recordOutputFailure(path_);
    }
  }

protected:
  int_type overflow(int_type ch) override {
    if (ch == traits_type::eof()) return traits_type::eof();
    *pptr() = static_cast<char>(ch);
    pbump(1);
    return sync() == 0 ? ch : traits_type::eof();
  }

  int sync() override {
    const char* p = pbase();
    const char* const end = pptr();
    pbump(static_cast<int>(p - end)); // also on failure, so bytes are never written twice
    const auto previousAction = std::signal(SIGPIPE, SIG_IGN); // a broken pipe must leave us free to finish the other reports
    while (p < end) {
      const auto n = write(pipe_.fd, p, static_cast<size_t>(end - p));
      if (n > 0) p += n;
      else if (n == 0 || errno != EINTR) break;
    }
    std::signal(SIGPIPE, previousAction);
    return p < end ? -1 : 0;
  }

private:
  std::string path_;
  std::vector<char> buffer_;
  Pipe pipe_;
};

class PipeOutStream : public std::ostream {
public:
  explicit PipeOutStream(const std::string& path) : std::ostream(nullptr), buf_(path) {
    rdbuf(&buf_);
  }
private:
  PipeOutStreamBuf buf_;
};

} // namespace

InputPipe openInputPipe(const std::string& path) {
  if (path.starts_with("tcp://")) return {socket_utils::openTcp(path), std::fclose};
  if (path.ends_with(".gz") || path.ends_with(".zst")) {
    // Keep the child with the FILE so closing it also checks the end of the input.
    auto pipe = std::make_unique<Pipe>(path, false);
    cookie_io_functions_t io{};
    io.read = [](void* p, char* buf, size_t n) { return read(static_cast<Pipe*>(p)->fd, buf, n); };
    io.close = [](void* p) {
      const std::unique_ptr<Pipe> child(static_cast<Pipe*>(p));
      return child->finish();
    };
    FILE* fp = fopencookie(pipe.get(), "r", io);
    if (!fp) {
      pipe->finish();
      throw std::runtime_error("Failed to open pipe for " + path);
    }
    pipe.release();
    return {fp, std::fclose};
  }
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
  if (path.ends_with(".gz") || path.ends_with(".zst")) return OutputFile(new PipeOutStream(path), {path});
  auto file = std::make_unique<std::ofstream>(path);
  if (!*file) {
    throw std::runtime_error("Failed to open file: " + path + ": " + std::strerror(errno));
  }
  return OutputFile(file.release(), {path});
}
