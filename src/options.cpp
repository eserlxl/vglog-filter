// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "options.h"
#include "log_filter.h"
#include <cstdio>
#include <stdexcept>

void usage(std::string_view prog) {
  if (const auto slash = prog.rfind('/'); slash != prog.npos) {
    prog.remove_prefix(slash + 1);
  }
  // Using stdio to avoid libstdc++ locale initialization that MSan flags
  std::fprintf(stdout, "Usage: %.*s [options] [input ...]\n\n", static_cast<int>(prog.size()),
               prog.data());

  std::fprintf(
      stdout,
      "Input\n"
      "  Read files or tcp://HOST:PORT in order. Use - or omit the inputs for stdin.\n"
      "  Use relative paths inside the current directory.\n\n"
      "  -k, --keep-debug-info         Keep the whole input and process entries as they arrive.\n"
      "  -m, --marker TEXT             Start after the last line containing the marker.\n"
      "                                Default is \"%.*s\".\n"
      "  --sanitizer NAME              Select a parser (auto, valgrind or asan). Default is auto.\n"
      "  --strict                      Fail on parse errors. Require a type and a nonzero PID.\n"
      "  -s, --stream                  Accepted for compatibility. It has no effect.\n\n",
      static_cast<int>(DEFAULT_MARKER.size()), DEFAULT_MARKER.data());

  std::fprintf(
      stdout,
      "Filters\n"
      "  --unique                      Remove duplicates. Keep the first error per signature.\n"
      "  -d, --depth N                 Use N stack frames per signature (default %d, 0 for all).\n"
      "  --include-type TEXT           Keep entries whose error type contains TEXT.\n"
      "  -e, --exclude-type TEXT       Drop entries whose error type contains TEXT.\n"
      "  --include-type-rx REGEX       Keep entries whose error type matches REGEX.\n"
      "  --exclude-type-rx REGEX       Drop entries whose error type matches REGEX.\n"
      "  --include-type-file FILE      Read error type substrings to keep from FILE.\n"
      "  --exclude-type-file FILE      Read error type substrings to drop from FILE.\n"
      "  --include-function TEXT       Keep entries with a function name containing TEXT.\n"
      "  --exclude-function TEXT       Drop entries with a function name containing TEXT.\n"
      "  --include-function-rx REGEX   Keep entries with a function name matching REGEX.\n"
      "  --exclude-function-rx REGEX   Drop entries with a function name matching REGEX.\n"
      "  --include-function-file FILE  Read function name substrings to keep from FILE.\n"
      "  --exclude-function-file FILE  Read function name substrings to drop from FILE.\n"
      "  --include-stack REGEX         Keep entries with a stack trace line matching REGEX.\n"
      "  --exclude-stack REGEX         Drop entries with a stack trace line matching REGEX.\n"
      "  --include-source TEXT         Keep entries with a frame location containing TEXT.\n"
      "  --exclude-source TEXT         Drop entries with a frame location containing TEXT.\n"
      "  --include-pid N               Keep entries from process N.\n"
      "  --exclude-pid N               Drop entries from process N.\n"
      "  --include-thread N            Keep entries from thread N.\n"
      "  --exclude-thread N            Drop entries from thread N.\n"
      "  --after TIME                  Keep entries at or after TIME.\n"
      "  --before TIME                 Keep entries at or before TIME.\n"
      "                                Use MM:SS, HH:MM:SS or DD:HH:MM:SS,\n"
      "                                with optional fractional seconds.\n"
      "  --min-severity LEVEL          Keep errors at or above LEVEL (Low, Medium or High).\n"
      "  --suppressions FILE           Drop errors matching a Memcheck suppression in FILE.\n"
      "  --max-errors N                Stop after writing N errors in total. 0 is unlimited.\n"
      "                                Diff mode always compares all unique errors.\n\n",
      DEFAULT_DEPTH);

  std::fputs(
      "Output\n"
      "  -o, --output FILE             Write the main output to FILE. Default is standard output.\n"
      "  -v, --verbose                 Keep addresses, frame prefixes and register values.\n"
      "  --color[=WHEN]                Color text (auto, always or never). Default is auto.\n"
      "  --context N                   Show up to N source lines on each side of the error line.\n"
      "  -j, --json                    Write one JSON object per error, one per line.\n"
      "  --json-array                  Write errors as a single JSON array.\n"
      "  --detailed-json               Write JSON with error type, IDs and stack details.\n"
      "  --github-actions              Add GitHub Actions error annotations to text output.\n"
      "  --rotate-size-mb N            Rotate before the next entry would exceed N MB (needs -o).\n"
      "  --rotate-backups N            Keep up to N rotated files (default 1, 0 for none).\n\n",
      stdout);

  std::fputs(
      "Reports\n"
      "  --diff FILE                   Compare unique errors with the baseline in FILE.\n"
      "                                Use stdin (-) on at most one side of the comparison.\n"
      "  --html-report FILE            Write an HTML report to FILE.\n"
      "  --markdown-report FILE        Write a Markdown report to FILE.\n"
      "  --csv-output FILE             Write errors to FILE as CSV.\n"
      "  --yaml-output FILE            Write errors to FILE as YAML.\n"
      "  --stats-json FILE             Write statistics to FILE as JSON.\n"
      "  --stats-format FORMAT         Set the statistics format for -p and -M (text or json).\n"
      "  --detailed-stats              Add counts by process and thread to JSON statistics.\n\n",
      stdout);

  std::fputs(
      "Other\n"
      "  --config FILE                 Load settings from a JSON file.\n"
      "  --dump-config FILE            Write the effective settings to FILE as JSON and exit.\n"
      "  -p, --progress                Show progress and final statistics on stderr.\n"
      "  -M, --memory                  Show peak memory on Linux and final statistics on stderr.\n"
      "  -V, --version                 Print the program version and exit.\n"
      "  -h, --help                    Show the command-line help and exit.\n\n",
      stdout);

  std::fputs(
      "Notes\n"
      "  By default, processing starts after the last marker in each input. With no marker,\n"
      "  the whole input is processed. Pipes hold entries until the end unless you use -k.\n"
      "  Entries held back for trimming use the latest filters after a config reload.\n"
      "  All matching entries are shown by default. Only text includes Valgrind banners\n"
      "  and summaries. Comparisons always use unique error signatures.\n\n",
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
    throw std::runtime_error("Rotation size (rotateSizeMb) requires output file (-o/--output)");
  }
  const auto checkRange = [](const char* name, auto value, int min, int max) {
    if (std::cmp_less(value, min) || std::cmp_greater(value, max)) {
      throw std::runtime_error(std::string(name) + " must be from " + std::to_string(min) + " to " +
                              std::to_string(max));
    }
  };
  checkRange("depth", depth, 0, 1000);
  checkRange("context", contextLines, 0, 100);
  checkRange("jobs", jobs, 1, 256);
  checkRange("rotateBackups (--rotate-backups)", rotation.rotateBackups, 0, 1000); // each rotation renames every backup
  static_cast<void>(LogFilter(filter)); // refuses malformed times and regular expressions
}
