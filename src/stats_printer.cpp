#include "stats_printer.h"
#include <algorithm>
#include <string_view>
#include <vector>
#include <map>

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
      std::map<int32_t, std::size_t> sortedTids(stats.errorCountsByTid.begin(), stats.errorCountsByTid.end());
       for (const auto& [tid, count] : sortedTids) {
            std::fprintf(out, "  TID %d: %zu\n", tid, count);
       }
  }
}

void StatsPrinter::printJson(const LogStats& stats, std::FILE* out, bool detailed) {
  json::Builder b;
  b.add("linesRead", static_cast<int64_t>(stats.linesRead));
  b.add("bytesProcessed", static_cast<int64_t>(stats.bytesProcessed));
  b.add("blocksFound", static_cast<int64_t>(stats.blocksFound));
  b.add("uniqueBlocks", static_cast<int64_t>(stats.uniqueBlocks));
  b.add("filteredCount", static_cast<int64_t>(stats.filteredCount));
  b.add("parseErrors", static_cast<int64_t>(stats.parseErrors));
  
  if (!stats.errorCounts.empty()) {
      b.startObject("errorCounts");
      for (const auto& [type, count] : stats.errorCounts) {
          b.add(type, static_cast<int64_t>(count));
      }
      b.endObject();
  }
  
  if (detailed) {
      const auto addIdCounts = [&b](std::string_view key, const auto& counts) {
          if (counts.empty()) return;
          b.startObject(key);
          for (const auto& [id, count] : counts) {
              b.add(std::to_string(id), static_cast<int64_t>(count));
          }
          b.endObject();
      };
      addIdCounts("errorCountsByTid", stats.errorCountsByTid);
      addIdCounts("errorCountsByPid", stats.errorCountsByPid);
  }

  std::string s = b.str();
  std::fprintf(out, "%s\n", s.c_str());
}
