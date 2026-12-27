// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yaml_log_writer.h"
#include "file_utils.h"
#include "json_utils.h" // For basic string escaping
#include <iostream>

YamlLogWriter::YamlLogWriter(const std::string& fname) : filename(fname) {
  out = openOutputFile(filename);
}

YamlLogWriter::~YamlLogWriter() {
  if (empty) *out << "[]\n"; // an empty file is no list for a YAML reader
  flushOutput(*out);
}

void YamlLogWriter::writeEntry(const LogEntry& entry) {
  empty = false;
  *out << "- type: \"" << json_utils::escape_string(entry.errorType) << "\"\n";
  if (entry.timestamp) {
    *out << "  timestamp: \"" << json_utils::escape_string(*entry.timestamp) << "\"\n";
  }
  *out << "  pid: " << entry.pid << "\n";
  if (entry.tid) {
    *out << "  tid: " << *entry.tid << "\n";
  }
  
  if (!entry.stackFrames.empty()) {
      *out << "  stack:\n";
      for (const auto& frame : entry.stackFrames) {
          *out << "    - function: \"" << json_utils::escape_string(frame.function) << "\"\n";
          if (!frame.location.empty()) {
            *out << "      location: \"" << json_utils::escape_string(frame.location) << "\"\n";
          }
      }
  }
  
  *out << "  signature: \"" << json_utils::escape_string(entry.signature) << "\"\n";
}
