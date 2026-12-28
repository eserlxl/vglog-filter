#include "stats_printer.h"
#include <algorithm>
#include <string_view>
#include <vector>

#include "json/simple_json_builder.h"

void StatsPrinter::printText(const LogStats& stats, std::FILE* out) {
  std::fprintf(out, "Valgrind Log Analysis Summary\n");
  std::fprintf(out, "=============================\n");
  std::fprintf(out, "Lines Read:      %zu\n", stats.linesRead);
  std::fprintf(out, "Bytes Processed: %zu\n", stats.bytesProcessed);
  std::fprintf(out, "Blocks Found:    %zu\n", stats.blocksFound);
  std::fprintf(out, "Unique Blocks:   %zu\n", stats.uniqueBlocks);
  std::fprintf(out, "Filtered Out:    %zu\n", stats.filteredCount);
  std::fprintf(out, "Parse Errors:    %zu\n", stats.parseErrors);
  std::fprintf(out, "\nError Counts by Type:\n");

  // Sort by count descending
  using Pair = std::pair<std::string, std::size_t>;
  std::vector<Pair> sortedCounts(stats.errorCounts.begin(), stats.errorCounts.end());
  std::sort(sortedCounts.begin(), sortedCounts.end(),
            [](const Pair& a, const Pair& b) { return a.second > b.second; });

  for (const auto& [type, count] : sortedCounts) {
    std::fprintf(out, "  %zu: %s\n", count, type.c_str());
  }
  
  if (!stats.errorCountsByTid.empty()) {
      std::fprintf(out, "\nError Counts by Thread ID:\n");
      for (const auto& [tid, count] : stats.errorCountsByTid) {
            std::fprintf(out, "  TID %d: %zu\n", tid, count);
      }
  }
  if (stats.errorCountsByPid.size() > 1) { // each process has its own thread 1
      std::fprintf(out, "\nError Counts by Process ID:\n");
      for (const auto& [pid, count] : stats.errorCountsByPid) {
            std::fprintf(out, "  PID %d: %zu\n", pid, count);
      }
  }
}

void StatsPrinter::printJson(const LogStats& stats, std::FILE* out, bool detailed) {
  json::Builder b;
  b.add("linesRead", stats.linesRead);
  b.add("bytesProcessed", stats.bytesProcessed);
  b.add("blocksFound", stats.blocksFound);
  b.add("uniqueBlocks", stats.uniqueBlocks);
  b.add("filteredCount", stats.filteredCount);
  b.add("parseErrors", stats.parseErrors);
  
  if (!stats.errorCounts.empty()) {
      b.startObject("errorCounts");
      for (const auto& [type, count] : stats.errorCounts) {
          b.add(type, count);
      }
      b.endObject();
  }
  
  if (detailed) {
      const auto addIdCounts = [&b](std::string_view key, const auto& counts) {
          if (counts.empty()) return;
          b.startObject(key);
          for (const auto& [id, count] : counts) {
              b.add(std::to_string(id), count);
          }
          b.endObject();
      };
      addIdCounts("errorCountsByTid", stats.errorCountsByTid);
      addIdCounts("errorCountsByPid", stats.errorCountsByPid);
  }

  std::string s = b.str();
  std::fprintf(out, "%s\n", s.c_str());
}
