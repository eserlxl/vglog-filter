// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "options.h"
#include "json/simple_json_builder.h"
#include <cstdio>
#include <stdexcept>

void usage(std::string_view prog) {
  // Using stdio to avoid libstdc++ locale initialization that MSan flags
  std::fprintf(stdout, "Usage: %.*s [options] [valgrind_log]\n\n", static_cast<int>(prog.size()),
               prog.data());

  std::fputs("Input\n", stdout);
  std::fputs("  valgrind_log            Path to Valgrind log file (default: stdin if omitted)\n",
             stdout);
  std::fputs("  -                       Read from stdin (explicit)\n\n", stdout);

  std::fputs("Options\n", stdout);
  std::fputs("  -k, --keep-debug-info   Keep the whole input and show entries as they are read.\n",
             stdout);
  std::fputs("  -v, --verbose           Show completely raw blocks (no address / \"at:\" scrub).\n",
             stdout);
  std::fputs("  -j, --json              Output JSON format.\n", stdout);
  std::fputs("  --detailed-json         Output detailed JSON with structured fields.\n", stdout);
  std::fputs("  --detailed-stats        Output detailed statistics (PID/TID breakdown).\n", stdout);
  std::fputs("  --markdown-report FILE  Write a Markdown report to FILE.\n", stdout);
  std::fprintf(stdout, "  -d N, --depth N         Signature depth (default: %d, 0 = unlimited).\n",
               DEFAULT_DEPTH);
  std::fprintf(stdout, "  -m S, --marker S        Marker string (default: \"%.*s\").\n",
               static_cast<int>(DEFAULT_MARKER.size()), DEFAULT_MARKER.data());
  std::fputs("  --max-errors N          Limit the number of error blocks output (default: 0 = "
             "unlimited).\n",
             stdout);
  std::fputs("  --after T, --before T    Keep only errors logged from / up to time T (HH:MM:SS[.mmm]); needs a\n"
             "                          log written with valgrind --time-stamp=yes.\n",
             stdout);
  std::fputs("  --min-severity S        Keep only errors of severity S (Low, Medium, High) or above;\n"
             "                          errors of unknown severity are dropped.\n",
             stdout);
  std::fputs("  --rotate-size-mb N      Rotate output log after N MB (requires -o).\n", stdout);
  std::fputs("  --rotate-backups N      Keep N backup files during rotation (default: 1, 0 = no "
             "backups).\n",
             stdout);
  std::fputs("  --strict                Enable strict parsing mode (abort on malformed blocks).\n",
             stdout);
  std::fputs("  --include-type S        Include only errors with types containing S (can occur "
             "multiple times).\n",
             stdout);
  std::fputs("  --include-function S    Include only errors with stack frames containing S (can "
             "occur multiple times).\n",
             stdout);
  std::fputs("  --exclude-function S    Exclude errors with stack frames containing S (can occur "
             "multiple times).\n",
             stdout);
  std::fputs("  --exclude-stack S       Exclude errors where stack matches regex S (can occur "
             "multiple times).\n",
             stdout);
  std::fputs("  --exclude-pid N         Exclude errors from PID N (can occur multiple times).\n",
             stdout);
  std::fputs("  --include-pid N         Include only errors from PID N (can occur multiple "
             "times).\n",
             stdout);
  std::fputs("  --include-thread N      Include only errors from Thread N (can occur multiple "
             "times).\n",
             stdout);
  std::fputs("  -s, --stream            Accepted for compatibility. It has no effect.\n", stdout);
  std::fputs("  -p, --progress          Show progress for large files.\n", stdout);
  std::fputs("  -M, --memory            Monitor memory usage during processing.\n", stdout);
  std::fputs("  -V, --version           Show version information.\n", stdout);
  std::fputs("  -h, --help              Show this help.\n\n", stdout);

  std::fputs("Notes\n", stdout);
  std::fputs(
      "  By default, only the part after the last marker in each input is processed.\n"
      "  An input without a marker is processed in full. Pipe entries appear at the end\n"
      "  because a later marker can discard earlier entries. Use -k for immediate output.\n"
      "  Entries held back for trimming use the latest filters after a config reload.\n\n",
      stdout);

  std::fputs("Examples\n", stdout);
  std::fprintf(stdout, "  %.*s log.txt                 # Process file\n",
               static_cast<int>(prog.size()), prog.data());
  std::fprintf(stdout, "  %.*s < log.txt               # Process from stdin\n",
               static_cast<int>(prog.size()), prog.data());
  std::fprintf(stdout, "  %.*s - < log.txt             # Explicit stdin\n",
               static_cast<int>(prog.size()), prog.data());
  std::fprintf(stdout, "  valgrind ./prog 2>&1 | %.*s -k  # Show piped entries as they arrive\n",
               static_cast<int>(prog.size()), prog.data());
}

void Options::validate() const {
  if (rotation.rotateSizeMb > 0 && outputFile.empty()) {
    throw std::runtime_error("Rotation size requires output file (-o/--output)");
  }
  if (depth < 0) {
      throw std::runtime_error("Depth cannot be negative");
  }
  if (jobs < 1) {
      throw std::runtime_error("Jobs must be at least 1");
  }
}

void Options::dump(std::ostream& out) const {
    json::Builder b;
    b.add("depth", depth);
    b.add("trim", trim);
    b.add("scrubRaw", scrubRaw);
    b.add("detailedStats", detailedStats);
    // Add missing fields for Iteration 2 completeness
    if (!outputFile.empty()) b.add("outputFile", outputFile);
    b.add("streamMode", streamMode);
    b.add("jsonOutput", jsonOutput);
    b.add("strictMode", strictMode);
    
    // Filter config nested
    b.startObject("filter");
    b.add("maxErrors", static_cast<int64_t>(filter.maxErrors));
    if (filter.minSeverity != LogEntry::Severity::Unknown)
        b.add("minSeverity", std::string(LogEntry::severityName(filter.minSeverity)));
    if (filter.timeAfter) b.add("timeAfter", *filter.timeAfter);
    if (filter.timeBefore) b.add("timeBefore", *filter.timeBefore);

    // Arrays helper
    auto dumpVec = [&](std::string_view key, const std::vector<std::string>& vec) {
        if (!vec.empty()) {
            b.startArray(key);
            for (const auto& s : vec) b.addElement(s);
            b.endArray();
        }
    };
    auto dumpIntVec = [&](std::string_view key, const std::vector<int32_t>& vec) {
        if (!vec.empty()) {
            b.startArray(key);
            for (auto v : vec) b.addElement(static_cast<int64_t>(v));
            b.endArray();
        }
    };

    dumpVec("excludeTypes", filter.excludeTypes);
    dumpVec("excludeStackPatterns", filter.excludeStackPatterns);
    dumpVec("includeType", filter.includeTypes);
    dumpVec("includeFunction", filter.includeFunctions);
    dumpVec("excludeFunction", filter.excludeFunctions);
    dumpVec("includeStackPatterns", filter.includeStackPatterns);
    dumpVec("includeSourcePaths", filter.includeSourcePaths);
    dumpVec("excludeSourcePaths", filter.excludeSourcePaths);
    
    // PIDs/Threads
    dumpIntVec("excludePids", filter.excludePids);
    dumpIntVec("includePids", filter.includePids);
    dumpIntVec("includeThreads", filter.includeThreads);
    dumpIntVec("excludeThreads", filter.excludeThreads);

    b.endObject();

    out << b.str() << "\n";
}

void Options::load(std::istream& in) {
    // Basic skeletal load - for iteration 4 we just want API existence or simple verification
    // In a real app we'd use a JSON parser. 
    // Here we'll just read simple key-values or unimplemented for now.
    (void)in;
}
