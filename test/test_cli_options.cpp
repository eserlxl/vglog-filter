// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "cli_parser.h"
#include "test_helpers.h"

#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using StrVec = std::vector<std::string>;
using IntVec = std::vector<int32_t>;

constexpr auto exTypeFile = "cli_options_exclude_type.txt";
constexpr auto inTypeFile = "cli_options_include_type.txt";
constexpr auto exFuncFile = "cli_options_exclude_func.txt";
constexpr auto inFuncFile = "cli_options_include_func.txt";
constexpr auto suppFile1 = "cli_options_supp_1.supp";
constexpr auto suppFile2 = "cli_options_supp_2.supp";

std::optional<Options> runParse(const StrVec& args) {
  StrVec storage;
  storage.reserve(args.size() + 1);
  storage.emplace_back("vglog-filter");
  storage.insert(storage.end(), args.begin(), args.end());

  std::vector<char*> argv;
  argv.reserve(storage.size() + 1);
  for (auto& s : storage) {
    argv.push_back(s.data());
  }
  argv.push_back(nullptr);
  return cli::parseArgs(static_cast<int>(storage.size()), argv.data());
}

std::string joinArgs(const StrVec& args) {
  if (args.empty()) {
    return "<none>";
  }
  std::string out;
  for (const auto& arg : args) {
    if (!out.empty()) {
      out.push_back(' ');
    }
    out += arg;
  }
  return out;
}

bool runTests() {
  struct Case {
    StrVec args;
    std::function<bool(const std::optional<Options>&)> check;
  };

  // The values differ from the defaults and from each other, so that a mistaken case fails.
  const std::vector<Case> cases = {
      // Defaults
      {{}, [](const auto& o) { return o && o->markers == StrVec{std::string{DEFAULT_MARKER}}; }},

      // Long options
      {{"--keep-debug-info"}, [](const auto& o) { return o && !o->trim; }},
      {{"--verbose"}, [](const auto& o) { return o && o->verbose && !o->scrubRaw; }},
      {{"--json"}, [](const auto& o) { return o && o->jsonOutput; }},
      {{"--output", "out.log"}, [](const auto& o) { return o && o->outputFile == "out.log"; }},
      {{"--depth", "7"}, [](const auto& o) { return o && o->depth == 7; }},
      {{"--marker", "MARK"}, [](const auto& o) { return o && o->markers == StrVec{"MARK"}; }},
      {{"--stream"}, [](const auto& o) { return o.has_value(); }},
      {{"--progress"}, [](const auto& o) { return o && o->showProgress; }},
      {{"--memory"}, [](const auto& o) { return o && o->monitorMemory; }},
      {{"--version"}, [](const auto& o) { return o && o->version; }},
      {{"--help"}, [](const auto& o) { return !o.has_value(); }},
      {{"--exclude-type", "ex-type"},
       [](const auto& o) { return o && o->filter.excludeTypes == StrVec{"ex-type"}; }},
      {{"--rotate-size-mb", "12"},
       [](const auto& o) { return o && o->rotation.rotateSizeMb == 12; }},
      {{"--rotate-backups", "5"},
       [](const auto& o) { return o && o->rotation.rotateBackups == 5; }},
      {{"--strict"}, [](const auto& o) { return o && o->strictMode; }},
      {{"--detailed-json"}, [](const auto& o) { return o && o->detailedJson && o->jsonOutput; }},
      {{"--exclude-stack", "ex-stack"},
       [](const auto& o) { return o && o->filter.excludeStackPatterns == StrVec{"ex-stack"}; }},
      {{"--max-errors", "9"}, [](const auto& o) { return o && o->filter.maxErrors == 9; }},
      {{"--include-type", "in-type"},
       [](const auto& o) { return o && o->filter.includeTypes == StrVec{"in-type"}; }},
      {{"--include-function", "in-func"},
       [](const auto& o) { return o && o->filter.includeFunctions == StrVec{"in-func"}; }},
      {{"--exclude-function", "ex-func"},
       [](const auto& o) { return o && o->filter.excludeFunctions == StrVec{"ex-func"}; }},
      {{"--detailed-stats"}, [](const auto& o) { return o && o->detailedStats; }},
      {{"--detailed-s"}, [](const auto& o) { return o && o->detailedStats && !o->detailedJson; }},
      {{"--json-array"}, [](const auto& o) { return o && o->jsonArray && o->jsonOutput; }},
      {{"--exclude-pid", "101"},
       [](const auto& o) { return o && o->filter.excludePids == IntVec{101}; }},
      {{"--include-pid", "202"},
       [](const auto& o) { return o && o->filter.includePids == IntVec{202}; }},
      {{"--include-thread", "303"},
       [](const auto& o) { return o && o->filter.includeThreads == IntVec{303}; }},
      {{"--after", "01:02:03"},
       [](const auto& o) { return o && o->filter.timeAfter == "01:02:03"; }},
      {{"--before", "04:05:06"},
       [](const auto& o) { return o && o->filter.timeBefore == "04:05:06"; }},
      {{"--stats-json", "stats.json"},
       [](const auto& o) { return o && o->statsFile == "stats.json"; }},
      {{"--include-stack", "in-stack"},
       [](const auto& o) { return o && o->filter.includeStackPatterns == StrVec{"in-stack"}; }},
      {{"--config", "cfg.json"}, [](const auto& o) { return o && o->configFile == "cfg.json"; }},
      {{"--color=always"}, [](const auto& o) { return o && o->colorMode == ColorMode::Always; }},
      {{"--color=never"}, [](const auto& o) { return o && o->colorMode == ColorMode::Never; }},
      {{"--color=never", "--color=auto"},
       [](const auto& o) { return o && o->colorMode == ColorMode::Auto; }},
      {{"--color"}, [](const auto& o) { return o && o->colorMode == ColorMode::Always; }},
      {{"--unique"}, [](const auto& o) { return o && o->uniqueOutput; }},
      {{"--context", "4"}, [](const auto& o) { return o && o->contextLines == 4; }},
      {{"--dump-config", "dump.json"},
       [](const auto& o) { return o && o->dumpConfig == "dump.json"; }},
      {{"--include-source", "src/foo.cpp"},
       [](const auto& o) { return o && o->filter.includeSourcePaths == StrVec{"src/foo.cpp"}; }},
      {{"--stats-format", "json"},
       [](const auto& o) { return o && o->statsFormat == Options::StatsFormat::json; }},
      {{"--stats-format", "json", "--stats-format", "text"},
       [](const auto& o) { return o && o->statsFormat == Options::StatsFormat::text; }},
      {{"--exclude-type-rx", "ex-type-rx.*"},
       [](const auto& o) { return o && o->filter.excludeTypesRegex == StrVec{"ex-type-rx.*"}; }},
      {{"--include-type-rx", "in-type-rx.*"},
       [](const auto& o) { return o && o->filter.includeTypesRegex == StrVec{"in-type-rx.*"}; }},
      {{"--exclude-function-rx", "ex-func-rx.*"},
       [](const auto& o) {
         return o && o->filter.excludeFunctionsRegex == StrVec{"ex-func-rx.*"};
       }},
      {{"--include-function-rx", "in-func-rx.*"},
       [](const auto& o) {
         return o && o->filter.includeFunctionsRegex == StrVec{"in-func-rx.*"};
       }},
      {{"--github-actions"}, [](const auto& o) { return o && o->githubActions; }},
      {{"--exclude-type-file", exTypeFile},
       [](const auto& o) { return o && o->filter.excludeTypes == StrVec{"ex-type-from-file"}; }},
      {{"--include-type-file", inTypeFile},
       [](const auto& o) { return o && o->filter.includeTypes == StrVec{"in-type-from-file"}; }},
      {{"--exclude-function-file", exFuncFile},
       [](const auto& o) {
         return o && o->filter.excludeFunctions == StrVec{"ex-func-from-file"};
       }},
      {{"--include-function-file", inFuncFile},
       [](const auto& o) {
         return o && o->filter.includeFunctions == StrVec{"in-func-from-file"};
       }},
      {{"--sanitizer", "valgrind"},
       [](const auto& o) { return o && o->sanitizerType == SanitizerType::Valgrind; }},
      {{"--sanitizer", "asan"},
       [](const auto& o) { return o && o->sanitizerType == SanitizerType::Asan; }},
      {{"--sanitizer", "asan", "--sanitizer", "auto"},
       [](const auto& o) { return o && o->sanitizerType == SanitizerType::Auto; }},
      {{"--html-report", "report.html"},
       [](const auto& o) { return o && o->htmlReport == "report.html"; }},
      {{"--markdown-report", "report.md"},
       [](const auto& o) { return o && o->markdownReport == "report.md"; }},
      {{"--diff", "base.log"}, [](const auto& o) { return o && o->diffBaseline == "base.log"; }},
      {{"--fail-on-new"}, [](const auto& o) { return o && o->failOnNew; }},
      {{"--suppressions", suppFile1},
       [](const auto& o) {
         return o && o->filter.suppressionRules.size() == 1 &&
                o->filter.suppressionRules[0].kind == SuppressionRule::Kind::Leak &&
                o->filter.suppressionFiles == StrVec{suppFile1};
       }},
      {{"--csv-output", "out.csv"}, [](const auto& o) { return o && o->csvOutput == "out.csv"; }},
      {{"--yaml-output", "out.yaml"},
       [](const auto& o) { return o && o->yamlOutput == "out.yaml"; }},
      {{"--min-severity", "High"},
       [](const auto& o) { return o && o->filter.minSeverity == LogEntry::Severity::High; }},
      {{"--min-severity", "Medium"},
       [](const auto& o) { return o && o->filter.minSeverity == LogEntry::Severity::Medium; }},
      {{"--min-severity", "Low"},
       [](const auto& o) { return o && o->filter.minSeverity == LogEntry::Severity::Low; }},

      // Short options (all entries of SHORT_OPTS in src/cli_parser.cpp)
      {{"-k"}, [](const auto& o) { return o && !o->trim; }},
      {{"-v"}, [](const auto& o) { return o && o->verbose && !o->scrubRaw; }},
      {{"-j"}, [](const auto& o) { return o && o->jsonOutput; }},
      {{"-o", "out-short.log"},
       [](const auto& o) { return o && o->outputFile == "out-short.log"; }},
      {{"-d", "8"}, [](const auto& o) { return o && o->depth == 8; }},
      {{"-m", "MARK-S"}, [](const auto& o) { return o && o->markers == StrVec{"MARK-S"}; }},
      {{"-s"}, [](const auto& o) { return o.has_value(); }},
      {{"-p"}, [](const auto& o) { return o && o->showProgress; }},
      {{"-M"}, [](const auto& o) { return o && o->monitorMemory; }},
      {{"-V"}, [](const auto& o) { return o && o->version; }},
      {{"-h"}, [](const auto& o) { return !o.has_value(); }},
      {{"-e", "ex-short"},
       [](const auto& o) { return o && o->filter.excludeTypes == StrVec{"ex-short"}; }},

      // Repeated options and file options that add up
      {{"-m", "m1", "--marker", "m2"},
       [](const auto& o) { return o && o->markers == StrVec{"m1", "m2"}; }},
      {{"-e", "t1", "--exclude-type", "t2", "--exclude-type-file", exTypeFile},
       [](const auto& o) {
         return o && o->filter.excludeTypes == StrVec{"t1", "t2", "ex-type-from-file"};
       }},
      {{"--include-type", "it1", "--include-type-file", inTypeFile},
       [](const auto& o) {
         return o && o->filter.includeTypes == StrVec{"it1", "in-type-from-file"};
       }},
      {{"--include-function", "if1", "--include-function-file", inFuncFile},
       [](const auto& o) {
         return o && o->filter.includeFunctions == StrVec{"if1", "in-func-from-file"};
       }},
      {{"--exclude-function", "ef1", "--exclude-function-file", exFuncFile},
       [](const auto& o) {
         return o && o->filter.excludeFunctions == StrVec{"ef1", "ex-func-from-file"};
       }},
      {{"--exclude-pid", "1", "--exclude-pid", "2", "--include-pid", "3", "--include-pid", "4",
        "--include-thread", "5", "--include-thread", "6"},
       [](const auto& o) {
         return o && o->filter.excludePids == IntVec{1, 2} &&
                o->filter.includePids == IntVec{3, 4} && o->filter.includeThreads == IntVec{5, 6};
       }},
      {{"--exclude-stack", "s1", "--exclude-stack", "s2", "--include-stack", "s3",
        "--include-stack", "s4", "--include-source", "a.c", "--include-source", "b.c"},
       [](const auto& o) {
         return o && o->filter.excludeStackPatterns == StrVec{"s1", "s2"} &&
                o->filter.includeStackPatterns == StrVec{"s3", "s4"} &&
                o->filter.includeSourcePaths == StrVec{"a.c", "b.c"};
       }},
      {{"--exclude-type-rx", "a", "--exclude-type-rx", "b", "--include-type-rx", "c",
        "--include-type-rx", "d", "--exclude-function-rx", "e", "--exclude-function-rx", "f",
        "--include-function-rx", "g", "--include-function-rx", "h"},
       [](const auto& o) {
         return o && o->filter.excludeTypesRegex == StrVec{"a", "b"} &&
                o->filter.includeTypesRegex == StrVec{"c", "d"} &&
                o->filter.excludeFunctionsRegex == StrVec{"e", "f"} &&
                o->filter.includeFunctionsRegex == StrVec{"g", "h"};
       }},
      {{"--suppressions", suppFile1, "--suppressions", suppFile2},
       [](const auto& o) {
         return o && o->filter.suppressionRules.size() == 2 &&
                o->filter.suppressionRules[0].kind == SuppressionRule::Kind::Leak &&
                o->filter.suppressionRules[1].kind == SuppressionRule::Kind::Free &&
                o->filter.suppressionFiles == StrVec{suppFile1, suppFile2};
       }},
  };

  for (const auto& c : cases) {
    TEST_ASSERT(c.check(runParse(c.args)), "option check failed: " + joinArgs(c.args));
  }

  const std::vector<StrVec> invalidParse = {
      {"--exclude-type-file", std::filesystem::absolute(exTypeFile)},
      {"-d", "5x"},
      {"--depth", "5x"},
      {"--rotate-size-mb", "1m"},
      {"--rotate-backups", "2b"},
      {"--max-errors", "3e"},
      {"--max-errors", "2147483648"},
      {"--exclude-pid", "4p"},
      {"--include-pid", "5p"},
      {"--include-thread", "6t"},
      {"--context", "7c"},
      {"--depth", ""},
      {"--rotate-size-mb", ""},
      {"--rotate-backups", ""},
      {"--max-errors", ""},
      {"--exclude-pid", ""},
      {"--include-pid", ""},
      {"--include-thread", ""},
      {"--context", ""},
      {"--depth", "-1"},
      {"--marker", ""},
      {"--detailed"},
      {"--no-such-option"},
      {"-Z"},
      {"--color=bogus"},
      {"--min-severity", "Critical"},
      {"--min-severity", ""},
      {"--sanitizer", "tsan"},
      {"--sanitizer", "val"},
      {"--stats-format", "xml"},
  };

  for (const auto& args : invalidParse) {
    TEST_ASSERT(throws_runtime_error([&] { runParse(args); }),
                "parseArgs accepted invalid command line: " + joinArgs(args));
  }

  // parseArgs stores these without checking ranges, timestamps, or regex syntax.
  const std::vector<StrVec> invalidValidate = {
      {"--depth", "1001"},
      {"--context", "101"},
      {"--rotate-backups", "1001"},
      {"--rotate-size-mb", "1"},
      {"--rotate-size-mb", "1", "--rotate-backups", "0"},
      {"--fail-on-new"},
      {"--after", "12:60:00"},
      {"--before", "bad-time"},
      {"--after", "01:00:00:00", "--before", "23:59:59.999"},
      {"--exclude-stack", "["},
      {"--include-stack", "["},
      {"--exclude-type-rx", "["},
      {"--include-type-rx", "["},
      {"--exclude-function-rx", "["},
      {"--include-function-rx", "["},
  };

  for (const auto& args : invalidValidate) {
    auto parsed = runParse(args);
    TEST_ASSERT(parsed.has_value(), "parseArgs did not return options for: " + joinArgs(args));
    TEST_ASSERT(throws_runtime_error([&] { parsed->validate(); }),
                "validate accepted invalid command line: " + joinArgs(args));
  }
  // The greatest values themselves are allowed.
  runParse({"--depth", "1000", "--context", "100", "--rotate-backups", "1000", "--rotate-size-mb", "1",
            "-o", "out.log"})->validate();

  return true;
}

} // namespace

int main() {
  const std::pair<const char*, const char*> files[] = {
      {exTypeFile, "ex-type-from-file\n"},
      {inTypeFile, "in-type-from-file\n"},
      {exFuncFile, "ex-func-from-file\n"},
      {inFuncFile, "in-func-from-file\n"},
      {suppFile1, "{\n  test_leak\n  Memcheck:Leak\n  fun:leakFn\n}\n"},
      {suppFile2, "{\n  test_free\n  Memcheck:Free\n  fun:freeFn\n}\n"},
  };

  for (const auto& [path, content] : files) {
    std::ofstream(path) << content;
  }

  bool ok = false;
  try {
    ok = runTests();
  } catch (const std::exception& e) {
    std::cerr << "FAIL: unexpected exception: " << e.what() << '\n';
    ok = false;
  }

  for (const auto& [path, content] : files) {
    std::filesystem::remove(path);
  }

  if (ok) {
    std::cout << "All CLI option tests passed!" << std::endl;
    return 0;
  }
  return 1;
}
