#pragma once

#include "log_stats.h"
#include <cstdio>

class StatsPrinter {
public:
  static void printText(const LogStats& stats, std::FILE* out);
  static void printJson(const LogStats& stats, std::FILE* out, bool detailed);
};
