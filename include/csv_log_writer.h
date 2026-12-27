// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ilog_writer.h"
#include "file_utils.h"
#include <string>

class CsvLogWriter : public ILogWriter {
public:
  explicit CsvLogWriter(const std::string& filename);

  void writeEntry(const LogEntry& entry) override;

private:
  OutputFile out;
};
