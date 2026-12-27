// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ilog_writer.h"
#include <memory>
#include <string>

class CsvLogWriter : public ILogWriter {
public:
  explicit CsvLogWriter(const std::string& filename);
  ~CsvLogWriter() override;

  void writeEntry(const LogEntry& entry) override;
  void flush() override;

private:
  std::unique_ptr<std::ostream> out;
  std::string filename;
  
  void writeHeader();
};
