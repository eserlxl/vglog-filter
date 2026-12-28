// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "file_utils.h"
#include "ilog_writer.h"
#include "log_entry.h"
#include "options.h"

#include <cstdio>
#include <string>
#include <string_view>

/**
 * @brief Handles writing processed logs to output (File or Stdout).
 *
 * Encapsulates logic for:
 * - Opening/Closing files (RAII)
 * - Log rotation based on size
 * - Formatting (JSON vs Raw)
 * - Flushing
 */
class LogWriter : public ILogWriter {
public:
  explicit LogWriter(const Options& options);
  ~LogWriter() override;

  /**
   * @brief Writes a structured log entry.
   *
   * Formats as JSON or Raw text based on options provided at construction.
   * Checks rotation limits before writing to files.
   *
   * @param entry The log entry to write.
   */
  void writeEntry(const LogEntry& entry) override;

  /// Writes non-error text in text mode.
  void writeRaw(const std::string& content) override;

private:
  void openFile();
  void rotate();
  void write(std::string_view text); ///< rotates the file first when the text would make it too large
  void put(std::string_view text);
  void appendText(std::string& out, std::string_view text) const;

  const Options& opt;
  FileHandle file;
  std::FILE* outFp = stdout;
  bool isFirstEntry = true;
  bool useColor;
  bool writeFailed = false;
};
