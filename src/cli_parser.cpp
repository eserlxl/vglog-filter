// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cli_parser.h"
#include "file_utils.h"
#include "parsers/suppression_parser.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <getopt.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace cli {

namespace {

inline constexpr int maxMarkerLength = 1024;

// Options::validate() checks the limits, for the config file as well.
[[nodiscard]] int parse_nonneg_int(std::string_view sv) {
  int value = 0;
  const auto* first = sv.data();
  const auto* last = sv.data() + sv.size();
  const auto [end, ec] = std::from_chars(first, last, value);
  if (ec != std::errc{} || end != last || value < 0) {
    throw std::runtime_error("Invalid integer: '" + std::string(sv) + "'");
  }
  return value;
}

[[nodiscard]] std::string parse_marker(std::string_view sv) {
  if (sv.size() > static_cast<size_t>(maxMarkerLength)) {
    throw std::runtime_error("Marker string too long (max " + std::to_string(maxMarkerLength) +
                             " characters)");
  }
  return std::string{sv};
}

void appendPatterns(std::vector<std::string>& patterns, const char* file,
                    const char* includeOption = nullptr) {
  const auto lines = readFileLines(file);
  if (includeOption && lines.empty())
    throw std::runtime_error(std::string("No patterns in ") + includeOption + " " + file);
  patterns.insert(patterns.end(), lines.begin(), lines.end());
}

struct Option {
  const char* name;
  int argument;
  char letter;
  void (*apply)(Options&);
  bool firstPassOnly = false; // for the lists that parseArgs() adds at the end of its second pass
};

constexpr auto OPTIONS = std::to_array<Option>({
    {"keep-debug-info", no_argument, 'k', [](Options& o) { o.trim = false; }},
    {"verbose", no_argument, 'v', [](Options& o) {
       o.verbose = true;
       o.scrubRaw = false;
     }},
    {"json", no_argument, 'j', [](Options& o) { o.jsonOutput = true; }},
    {"output", required_argument, 'o', [](Options& o) { o.outputFile = optarg; }},
    {"depth", required_argument, 'd', [](Options& o) { o.depth = parse_nonneg_int(optarg); }},
    {"marker", required_argument, 'm',
     [](Options& o) { o.markers.push_back(parse_marker(optarg)); }},
    {"stream", no_argument, 's', [](Options&) {}}, // has no effect any more
    {"progress", no_argument, 'p', [](Options& o) { o.showProgress = true; }},
    {"memory", no_argument, 'M', [](Options& o) { o.monitorMemory = true; }},
    {"version", no_argument, 'V', [](Options& o) { o.version = true; }},
    {"help", no_argument, 'h', nullptr}, // usage() needs argv[0].
    {"exclude-type", required_argument, 'e',
     [](Options& o) { o.filter.excludeTypes.emplace_back(optarg); }, true},
    {"rotate-size-mb", required_argument, 0,
     [](Options& o) { o.rotation.rotateSizeMb = static_cast<size_t>(parse_nonneg_int(optarg)); }},
    {"rotate-backups", required_argument, 0,
     [](Options& o) { o.rotation.rotateBackups = static_cast<size_t>(parse_nonneg_int(optarg)); }},
    {"strict", no_argument, 0, [](Options& o) { o.strictMode = true; }},
    {"detailed-json", no_argument, 0, [](Options& o) {
       o.detailedJson = true;
       o.jsonOutput = true;
     }},
    {"exclude-stack", required_argument, 0,
     [](Options& o) { o.filter.excludeStackPatterns.emplace_back(optarg); }},
    {"max-errors", required_argument, 0,
     [](Options& o) { o.filter.maxErrors = static_cast<size_t>(parse_nonneg_int(optarg)); }},
    {"include-type", required_argument, 0,
     [](Options& o) { o.filter.includeTypes.emplace_back(optarg); }, true},
    {"include-function", required_argument, 0,
     [](Options& o) { o.filter.includeFunctions.emplace_back(optarg); }, true},
    {"exclude-function", required_argument, 0,
     [](Options& o) { o.filter.excludeFunctions.emplace_back(optarg); }, true},
    {"detailed-stats", no_argument, 0, [](Options& o) { o.detailedStats = true; }},
    {"json-array", no_argument, 0, [](Options& o) {
       o.jsonArray = true;
       o.jsonOutput = true;
     }},
    {"exclude-pid", required_argument, 0,
     [](Options& o) { o.filter.excludePids.push_back(parse_nonneg_int(optarg)); }},
    {"include-pid", required_argument, 0,
     [](Options& o) { o.filter.includePids.push_back(parse_nonneg_int(optarg)); }},
    {"include-thread", required_argument, 0,
     [](Options& o) { o.filter.includeThreads.push_back(parse_nonneg_int(optarg)); }},
    {"exclude-thread", required_argument, 0,
     [](Options& o) { o.filter.excludeThreads.push_back(parse_nonneg_int(optarg)); }},
    {"after", required_argument, 0, [](Options& o) { o.filter.timeAfter = optarg; }},
    {"before", required_argument, 0, [](Options& o) { o.filter.timeBefore = optarg; }},
    {"stats-json", required_argument, 0, [](Options& o) { o.statsFile = optarg; }},
    {"include-stack", required_argument, 0,
     [](Options& o) { o.filter.includeStackPatterns.emplace_back(optarg); }},
    {"config", required_argument, 0, [](Options& o) { o.configFile = optarg; }},
    {"color", optional_argument, 0, [](Options& o) {
       if (!optarg) o.colorMode = ColorMode::Always;
       else if (!parseEnum(optarg, o.colorMode))
         throw std::runtime_error("Invalid color mode: " + std::string(optarg));
     }},
    {"unique", no_argument, 0, [](Options& o) { o.uniqueOutput = true; }},
    {"context", required_argument, 0,
     [](Options& o) { o.contextLines = parse_nonneg_int(optarg); }},
    {"dump-config", required_argument, 0, [](Options& o) { o.dumpConfig = optarg; }},
    {"include-source", required_argument, 0,
     [](Options& o) { o.filter.includeSourcePaths.emplace_back(optarg); }},
    {"exclude-source", required_argument, 0,
     [](Options& o) { o.filter.excludeSourcePaths.emplace_back(optarg); }},
    {"stats-format", required_argument, 0, [](Options& o) {
       if (!parseEnum(optarg, o.statsFormat))
         throw std::runtime_error("Invalid stats-format: must be 'text' or 'json'");
     }},
    {"exclude-type-rx", required_argument, 0,
     [](Options& o) { o.filter.excludeTypesRegex.emplace_back(optarg); }},
    {"include-type-rx", required_argument, 0,
     [](Options& o) { o.filter.includeTypesRegex.emplace_back(optarg); }},
    {"exclude-function-rx", required_argument, 0,
     [](Options& o) { o.filter.excludeFunctionsRegex.emplace_back(optarg); }},
    {"include-function-rx", required_argument, 0,
     [](Options& o) { o.filter.includeFunctionsRegex.emplace_back(optarg); }},
    {"github-actions", no_argument, 0, [](Options& o) { o.githubActions = true; }},
    {"exclude-type-file", required_argument, 0,
     [](Options& o) { appendPatterns(o.filter.excludeTypes, optarg); }, true},
    {"include-type-file", required_argument, 0,
     [](Options& o) { appendPatterns(o.filter.includeTypes, optarg, "--include-type-file"); }, true},
    {"exclude-function-file", required_argument, 0,
     [](Options& o) { appendPatterns(o.filter.excludeFunctions, optarg); }, true},
    {"include-function-file", required_argument, 0,
     [](Options& o) { appendPatterns(o.filter.includeFunctions, optarg, "--include-function-file"); }, true},
    {"sanitizer", required_argument, 0, [](Options& o) {
       if (!parseEnum(optarg, o.sanitizerType))
         throw std::runtime_error("Invalid sanitizer type: " + std::string(optarg));
     }},
    {"html-report", required_argument, 0, [](Options& o) { o.htmlReport = optarg; }},
    {"markdown-report", required_argument, 0, [](Options& o) { o.markdownReport = optarg; }},
    {"diff", required_argument, 0, [](Options& o) { o.diffBaseline = optarg; }},
    {"suppressions", required_argument, 0,
     [](Options& o) { SuppressionParser::parseFile(optarg, o.filter); }, true},
    {"csv-output", required_argument, 0, [](Options& o) { o.csvOutput = optarg; }},
    {"yaml-output", required_argument, 0, [](Options& o) { o.yamlOutput = optarg; }},
    {"min-severity", required_argument, 0, [](Options& o) {
       if (!parseEnum(optarg, o.filter.minSeverity))
         throw std::runtime_error("Invalid --min-severity (use Low, Medium or High): " +
                                  std::string(optarg));
     }},
});

constexpr auto LONG_OPTS = [] {
  std::array<option, OPTIONS.size() + 1> result{};
  // getopt_long can treat options with the same value as aliases when matching a prefix.
  int code = 1000;
  for (size_t i = 0; i < OPTIONS.size(); ++i) {
    const auto& opt = OPTIONS[i];
    result[i] = {opt.name, opt.argument, nullptr, opt.letter ? opt.letter : code++};
  }
  return result;
}();

constexpr auto SHORT_OPTS = [] {
  std::array<char, 2 * OPTIONS.size() + 1> result{};
  size_t n = 0;
  for (const auto& opt : OPTIONS) {
    if (!opt.letter) continue;
    result[n++] = opt.letter;
    if (opt.argument == required_argument) result[n++] = ':';
  }
  return result;
}();

} // namespace

std::optional<Options> parseArgs(int argc, char* argv[], Options opt) {
  if (argc < 1 || argv == nullptr) {
    throw std::runtime_error("Invalid command line arguments");
  }

  const bool replay = !opt.configFile.empty();
  // Reinitialize getopt's permutation state for the second pass.
  optind = 0;

  for (;;) {
    int longIndex = -1;
    const int c = ::getopt_long(argc, argv, SHORT_OPTS.data(), LONG_OPTS.data(), &longIndex);
    if (c == -1)
      break;

    const auto entry = longIndex >= 0 ? OPTIONS.begin() + longIndex
                                      : std::ranges::find(OPTIONS, c, &Option::letter);
    if (entry == OPTIONS.end() || !entry->apply) {
      usage(argv[0]);
      if (entry == OPTIONS.end())
        throw std::runtime_error("Invalid option. Use -h for help.");
      return std::nullopt;
    }
    if (optarg && *optarg == '\0') {
      const auto name = longIndex >= 0 ? std::string("--") + entry->name
                                       : std::string("-") + entry->letter;
      throw std::runtime_error("Value cannot be empty for " + name);
    }
    if (replay && entry->firstPassOnly)
      continue; // added below from the first pass, so that no file is read twice

    entry->apply(opt);
    if (c == 'V') return opt;
  }

  if (replay) {
    const auto append = [](auto& target, const auto& fromCli) {
      target.insert(target.end(), fromCli.begin(), fromCli.end());
    };
    append(opt.filter.excludeTypes, opt.cliFilter.excludeTypes);
    append(opt.filter.includeTypes, opt.cliFilter.includeTypes);
    append(opt.filter.excludeFunctions, opt.cliFilter.excludeFunctions);
    append(opt.filter.includeFunctions, opt.cliFilter.includeFunctions);
    append(opt.filter.suppressionRules, opt.cliFilter.suppressionRules);
    append(opt.filter.suppressionFiles, opt.cliFilter.suppressionFiles);
  }

  if (opt.markers.empty()) {
    opt.markers.push_back(std::string(DEFAULT_MARKER));
  }

  return opt;
}

} // namespace cli
