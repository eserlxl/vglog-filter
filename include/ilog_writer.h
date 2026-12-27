#pragma once

#include "diff_engine.h"
#include "log_entry.h"
#include "log_stats.h"

#include <cstdio>
#include <string>

class ILogWriter {
public:
  virtual ~ILogWriter() = default;

  virtual void writeEntry(const LogEntry& entry) = 0;
  virtual void writeRaw(const std::string&) {}
  virtual void writeStats(const LogStats&) {}
  virtual void writeStatsJson(const LogStats&, const std::string&) const {}
  virtual void writeDiffSummary(const DiffEngine::DiffStats&) {}
  virtual void flush() {}
};
