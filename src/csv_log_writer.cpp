// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "csv_log_writer.h"
#include "file_utils.h"
#include <iomanip>
#include <string_view>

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

  const auto writeField = [this](std::string_view field) -> std::ostream& {
    if (field.find_first_of(",\"\r\n") == std::string_view::npos)
      return *out << field;
    return *out << std::quoted(field, '"', '"');
  };

  writeField(entry.timestamp ? *entry.timestamp : std::string_view{}) << ',' << entry.pid << ',';
  if (entry.tid) *out << *entry.tid;
  *out << ',';
  writeField(entry.errorType) << ',';
  writeField(file) << ',' << line << ',';
  writeField(frame ? frame->function : std::string_view{}) << ',';
  writeField(entry.signature) << '\n';
}
