// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#pragma once

#include "file_utils.h"
#include "ilog_writer.h"
#include "log_entry.h"
#include "log_filter.h"
#include "log_writer.h" // Keep for default impl creation? Or prefer ILogWriter?
#include "options.h"
#include "source_loader.h"
#include "parsers/i_parser.h"
#include "threading/thread_pool.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <future>
#include <iosfwd>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Basic processing statistics
struct LogStats {
  std::size_t linesRead = 0;
  std::size_t bytesProcessed = 0;
  std::size_t blocksFound = 0;
  std::size_t uniqueBlocks = 0;
  std::size_t filteredCount = 0;
  std::size_t parseErrors = 0;
  std::unordered_map<std::string, std::size_t> errorCounts;
  std::unordered_map<int32_t, std::size_t> errorCountsByPid;
  std::unordered_map<int32_t, std::size_t> errorCountsByTid;
};

/**
 * @brief Main processor class for Valgrind logs.
 *
 * Handles reading input streams, identifying error blocks, filtering them based on Options,
 * and dispatching to LogWriter.
 * Not thread-safe.
 */
class LogProcessor {
public:
  using Str = std::string;
  using VecS = std::vector<Str>;
  using StrSpan = std::span<const Str>;

  /**
   * @brief Constructs a new Log Processor.
   * @param options Configuration options. Must remain valid for object lifetime.
   * @param writer Optional custom writer (dependency injection). If null, creates default LogWriter.
   */
  explicit LogProcessor(const Options& options, std::unique_ptr<ILogWriter> writer = nullptr);
  ~LogProcessor();

  /**
   * @brief Process logs from a C++ input stream (e.g. ifstream).
   * @param in Input stream to read from.
   */
  void processStream(std::istream& in);

  /**
   * @brief Process logs from a C file pointer (e.g. stdin).
   * @param fp C file pointer (must be valid).
   */
  void processStreamCFile(std::FILE* fp);

  /**
   * @brief Process a pre-loaded vector of log lines.
   * @param lines Vector of strings representing lines.
   */
  void processLines(const VecS& lines);

  /**
   * @brief Get the current processing statistics.
   * @return const LogStats& Reference to stats struct.
   */
  [[nodiscard]] const LogStats& getStats() const noexcept {
    return stats;
  }

  [[nodiscard]] bool maxErrorsReached() const noexcept {
    return opt.filter.maxErrors > 0 && writtenEntries >= opt.filter.maxErrors;
  }

  /**
   * @brief Print statistics to a file pointer.
   * @param out Output C file pointer.
   */
  void printStats(std::FILE* out) const;
  void saveStatsJson() const; // Iteration 1
  void flush();

private:
  struct OpenBlock {
    std::string raw;
    std::size_t startLine;
  };

  struct RawBlock {
    std::string content;
    const parsers::IParser* parser;
    int32_t pid = 0;
    std::optional<int32_t> tid;
  };

  struct ProcessedResult {
    LogEntry entry;
    bool kept = false;
    bool error = false;
    std::string errorMessage;
  };

  struct PendingResult {
    std::future<ProcessedResult> result;
    std::size_t linesRead; // when the block was complete
  };

  template <typename NextLine>
  void processInput(NextLine&& nextLine, std::size_t totalBytes, bool trimWhileReading);
  void processLine(std::string_view line, std::vector<RawBlock>* heldBlocks);
  void noteThread(std::string_view line);
  void endBlock(int32_t pid, std::vector<RawBlock>* heldBlocks);
  void endBlocks(std::vector<RawBlock>* heldBlocks = nullptr);
  void submit(RawBlock&& block);
  void consumeNext();
  void drain();
  void clearCurrentState() noexcept;
  [[nodiscard]] bool isMarker(std::string_view line) const;
  [[nodiscard]] std::size_t findMarker(const VecS& lines) const;

  // Helper for debug logging
  void logDebug(std::string_view msg) const noexcept;
  // Re-reads the filters from the config file; keeps the current ones on any error.
  void reloadConfig();

  [[nodiscard]] ProcessedResult processBlock(RawBlock&& block) const;
  void finalizeResult(ProcessedResult& res);

  const Options& opt;
  LogFilter filter;

  std::unordered_set<Str> seen;

  // Stats
  LogStats stats;
  std::size_t writtenEntries = 0;

  // Writer
  std::unique_ptr<ILogWriter> writer;

  std::unique_ptr<const parsers::IParser> valgrindParser;
  std::unique_ptr<const parsers::IParser> asanParser;
  const parsers::IParser* parser;

  std::unordered_map<int32_t, OpenBlock> openBlocks;
  std::unordered_map<int32_t, int32_t> currentThreads; // by process
  int32_t currentPid = 0;

  mutable SourceLoader sourceLoader; // Iteration 2: Cache source files

  std::deque<PendingResult> pendingResults;
  // Declared after the parsers and filter so workers join before they are destroyed.
  std::unique_ptr<ThreadPool> threadPool;
};
