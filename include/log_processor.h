// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#pragma once

#include "ilog_writer.h"
#include "log_entry.h"
#include "log_filter.h"
#include "log_stats.h"
#include "options.h"
#include "source_loader.h"
#include "parsers/i_parser.h"
#include "threading/thread_pool.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <future>
#include <iosfwd>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

/// Call it after the readable part was processed, so that a damaged input still gives its results.
void throwIfReadFailed(bool failed);

/**
 * @brief Main processor class for Valgrind logs.
 *
 * Handles reading input streams, identifying error blocks, filtering them based on Options,
 * and dispatching to ILogWriter.
 * Not thread-safe.
 */
class LogProcessor {
public:
  using Str = std::string;

  /// Both options and writer must outlive the processor. Without signatures the entries get none and the statistics
  /// count no kinds, which saves up to half of the time.
  LogProcessor(const Options& options, ILogWriter& writer, bool signatures = true);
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
   * @brief Get the current processing statistics.
   * @return const LogStats& Reference to stats struct.
   */
  [[nodiscard]] const LogStats& getStats() const noexcept {
    return stats;
  }

  [[nodiscard]] bool maxErrorsReached() const noexcept {
    return opt.filter.maxErrors > 0 && writtenEntries >= opt.filter.maxErrors;
  }


private:
  struct OpenBlock {
    std::string raw;
    std::size_t startLine;
    std::size_t lastHeadline = 0; // where it begins in raw
    bool annotation = false;      // only a headline behind "##[error]" so far

    [[nodiscard]] std::string_view lastPart() const { return std::string_view(raw).substr(lastHeadline); }
  };

  struct RawBlock {
    std::string content;
    std::size_t startLine;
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
    std::size_t linesRead, bytesProcessed; // when the block was complete
  };

  template <typename NextLine>
  void processInput(NextLine&& nextLine, std::size_t totalBytes, bool trimWhileReading, std::size_t lineNumber = 0);
  void processLine(std::string_view line, std::size_t lineNumber, std::vector<RawBlock>* heldBlocks);
  void checkUnread(std::string_view line);
  void noteThread(std::string_view line);
  void moveThreadLine(LogEntry& entry, bool written);
  void endBlock(int32_t pid, std::vector<RawBlock>* heldBlocks);
  void endBlocks(std::vector<RawBlock>* heldBlocks);
  void submit(RawBlock&& block);
  void consumeNext();
  void drain();
  void clearCurrentState() noexcept;
  [[nodiscard]] bool isMarker(std::string_view line) const;

  // Re-reads the filters from the config file; keeps the current ones on any error.
  void reloadConfig();

  [[nodiscard]] ProcessedResult processBlock(RawBlock&& block) const;
  bool count(const LogEntry& entry);
  void finalizeResult(ProcessedResult& res);

  const Options& opt;
  ILogWriter& writer;
  LogFilter filter;
  bool needsSignatures;

  std::unordered_map<Str, std::size_t> seen; // every signature has a number
  std::set<std::pair<int32_t, std::size_t>> seenByPid, seenByTid;

  // Stats
  LogStats stats;
  std::size_t writtenEntries = 0;

  const parsers::IParser* parser = nullptr;

  std::map<int32_t, OpenBlock> openBlocks;
  std::map<int32_t, int32_t> currentThreads; // by process
  std::map<int32_t, std::string> threadLines; // by process, above an error that was left out
  int32_t currentPid = 0;
  std::vector<Str> reportPrefix; // in front of the lines of a sanitizer report, one part for each tool that adds one
  bool prefixed = false; // the line of a tool stood behind other text
  bool warnedUnread = false;
  bool progressOpen = false; // on the terminal, "Processing ..." stands where the next result goes

  SourceLoader sourceLoader;

  std::deque<PendingResult> pendingResults;
  // Declared after the filter so workers join before it is destroyed.
  std::unique_ptr<ThreadPool> threadPool;
};
