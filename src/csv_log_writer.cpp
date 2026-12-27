// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "csv_log_writer.h"
#include "file_utils.h"
#include <ostream>

namespace {
std::string escapeCsv(std::string_view s) {
  if (s.find_first_of(",\"\r\n") == std::string_view::npos) {
    return std::string(s);
  }

  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (char c : s) {
    if (c == '"') {
      out.push_back('"');
    }
    out.push_back(c);
  }
  out.push_back('"');
  return out;
}
} // namespace

CsvLogWriter::CsvLogWriter(const std::string& fname) : out(openOutputFile(fname)) {
  *out << "Timestamp,PID,TID,ErrorType,SourceFile,Line,Function,Signature\n";
}

CsvLogWriter::~CsvLogWriter() {
  flushOutput(*out);
}

void CsvLogWriter::writeEntry(const LogEntry& entry) {
  const auto* frame = entry.getPrimaryFrame();
  const auto [file, line] = frame ? frame->fileAndLine()
                                 : std::pair<std::string_view, std::string_view>{};

  *out << escapeCsv(entry.timestamp.value_or("")) << ","
       << entry.pid << ","
       << (entry.tid ? std::to_string(*entry.tid) : "") << ","
       << escapeCsv(entry.errorType) << ","
       << escapeCsv(file) << ","
       << line << ","
       << escapeCsv(frame ? frame->function : std::string_view{}) << ","
       << escapeCsv(entry.signature) << "\n";
}
