// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "csv_log_writer.h"
#include "file_utils.h"
#include <iostream>
#include <sstream>

namespace {
std::string escapeCsv(std::string_view s) {
  bool needsQuotes = false;
  for (char c : s) {
    if (c == ',' || c == '"' || c == '\n' || c == '\r') {
      needsQuotes = true;
      break;
    }
  }

  if (!needsQuotes) {
    return std::string(s);
  }

  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (char c : s) {
    if (c == '"') {
      out.push_back('"'); // Escape quote with quote
    }
    out.push_back(c);
  }
  out.push_back('"');
  return out;
}
} // namespace

CsvLogWriter::CsvLogWriter(const std::string& fname) : filename(fname) {
  out = openOutputFile(filename);
  writeHeader();
}

CsvLogWriter::~CsvLogWriter() {
  if (out) flushOutput(*out);
}

void CsvLogWriter::writeHeader() {
  if (out) {
    *out << "Timestamp,PID,TID,ErrorType,SourceFile,Line,Function,Signature\n";
  }
}

void CsvLogWriter::writeEntry(const LogEntry& entry) {
  if (!out) return;

  const auto* frame = entry.getPrimaryFrame();
  const auto [file, line] = frame ? frame->fileAndLine()
                                 : std::pair<std::string_view, std::string_view>{};

  *out << escapeCsv(entry.timestamp.value_or("")) << ","
       << escapeCsv(std::to_string(entry.pid)) << ","
       << (entry.tid ? std::to_string(*entry.tid) : "") << ","
       << escapeCsv(entry.errorType) << ","
       << escapeCsv(file) << ","
       << escapeCsv(line) << ","
       << escapeCsv(frame ? frame->function : std::string_view{}) << ","
       << escapeCsv(entry.signature) << "\n";
}
