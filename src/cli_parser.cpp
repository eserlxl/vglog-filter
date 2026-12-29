// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cli_parser.h"
#include "file_utils.h"
#include "parsers/suppression_parser.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <climits>
#include <cstring>
#include <getopt.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace cli {

namespace {

// Options::validate() checks the limits, for the config file as well.
template <typename T>
void parseNumber(T& field) {
  int value = 0;
  const auto* last = optarg + std::strlen(optarg);
  const auto [end, ec] = std::from_chars(optarg, last, value);
  if (ec != std::errc{} || end != last || value < 0)
    throw std::runtime_error("'" + std::string(optarg) + "' is not a whole number from 0 to " + std::to_string(INT_MAX));
  field = static_cast<T>(value);
}

void parseChoice(auto& field) {
  if (!parseEnum(optarg, field))
    throw std::runtime_error("'" + std::string(optarg) + "' is not " + enumChoices(field, false));
}

void appendPatterns(std::vector<std::string>& patterns, bool requirePattern = false) {
  const auto lines = readFileLines(optarg);
  if (requirePattern && lines.empty())
    throw std::runtime_error(std::string("No patterns in ") + optarg);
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
    {"depth", required_argument, 'd', [](Options& o) { parseNumber(o.depth); }},
    {"marker", required_argument, 'm', [](Options& o) {
       constexpr size_t maxMarkerLength = 1024;
       const std::string_view marker(optarg);
       if (marker.size() > maxMarkerLength)
         throw std::runtime_error("Marker string too long (max " + std::to_string(maxMarkerLength) + " bytes)");
       o.markers.emplace_back(marker);
     }},
    {"stream", no_argument, 's', [](Options&) {}}, // has no effect any more
    {"progress", no_argument, 'p', [](Options& o) { o.showProgress = true; }},
    {"memory", no_argument, 'M', [](Options& o) { o.monitorMemory = true; }},
    {"version", no_argument, 'V', [](Options& o) { o.version = true; }},
    {"help", no_argument, 'h', nullptr}, // usage() needs argv[0].
    {"exclude-type", required_argument, 'e',
     [](Options& o) { o.filter.excludeTypes.emplace_back(optarg); }, true},
    {"rotate-size-mb", required_argument, 0, [](Options& o) { parseNumber(o.rotation.rotateSizeMb); }},
    {"rotate-backups", required_argument, 0, [](Options& o) { parseNumber(o.rotation.rotateBackups); }},
    {"strict", no_argument, 0, [](Options& o) { o.strictMode = true; }},
    {"detailed-json", no_argument, 0, [](Options& o) {
       o.detailedJson = true;
       o.jsonOutput = true;
     }},
    {"exclude-stack", required_argument, 0,
     [](Options& o) { o.filter.excludeStackPatterns.emplace_back(optarg); }},
    {"max-errors", required_argument, 0, [](Options& o) { parseNumber(o.filter.maxErrors); }},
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
    {"exclude-pid", required_argument, 0, [](Options& o) { parseNumber(o.filter.excludePids.emplace_back()); }},
    {"include-pid", required_argument, 0, [](Options& o) { parseNumber(o.filter.includePids.emplace_back()); }},
    {"include-thread", required_argument, 0, [](Options& o) { parseNumber(o.filter.includeThreads.emplace_back()); }},
    {"exclude-thread", required_argument, 0, [](Options& o) { parseNumber(o.filter.excludeThreads.emplace_back()); }},
    {"after", required_argument, 0, [](Options& o) { o.filter.timeAfter = optarg; }},
    {"before", required_argument, 0, [](Options& o) { o.filter.timeBefore = optarg; }},
    {"stats-json", required_argument, 0, [](Options& o) { o.statsFile = optarg; }},
    {"include-stack", required_argument, 0,
     [](Options& o) { o.filter.includeStackPatterns.emplace_back(optarg); }},
    {"config", required_argument, 0, [](Options& o) { o.configFile = optarg; }},
    {"color", optional_argument, 0, [](Options& o) {
       if (!optarg) o.colorMode = ColorMode::Always;
       else parseChoice(o.colorMode);
     }},
    {"unique", no_argument, 0, [](Options& o) { o.uniqueOutput = true; }},
    {"context", required_argument, 0, [](Options& o) { parseNumber(o.contextLines); }},
    {"dump-config", required_argument, 0, [](Options& o) { o.dumpConfig = optarg; }},
    {"include-source", required_argument, 0,
     [](Options& o) { o.filter.includeSourcePaths.emplace_back(optarg); }},
    {"exclude-source", required_argument, 0,
     [](Options& o) { o.filter.excludeSourcePaths.emplace_back(optarg); }},
    {"stats-format", required_argument, 0, [](Options& o) { parseChoice(o.statsFormat); }},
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
     [](Options& o) { appendPatterns(o.filter.excludeTypes); }, true},
    {"include-type-file", required_argument, 0,
     [](Options& o) { appendPatterns(o.filter.includeTypes, true); }, true},
    {"exclude-function-file", required_argument, 0,
     [](Options& o) { appendPatterns(o.filter.excludeFunctions); }, true},
    {"include-function-file", required_argument, 0,
     [](Options& o) { appendPatterns(o.filter.includeFunctions, true); }, true},
    {"sanitizer", required_argument, 0, [](Options& o) { parseChoice(o.sanitizerType); }},
    {"html-report", required_argument, 0, [](Options& o) { o.htmlReport = optarg; }},
    {"markdown-report", required_argument, 0, [](Options& o) { o.markdownReport = optarg; }},
    {"diff", required_argument, 0, [](Options& o) { o.diffBaseline = optarg; }},
    {"fail-on-new", no_argument, 0, [](Options& o) { o.failOnNew = true; }},
    {"suppressions", required_argument, 0,
     [](Options& o) { SuppressionParser::parseFile(optarg, o.filter); }, true},
    {"csv-output", required_argument, 0, [](Options& o) { o.csvOutput = optarg; }},
    {"yaml-output", required_argument, 0, [](Options& o) { o.yamlOutput = optarg; }},
    {"min-severity", required_argument, 0, [](Options& o) { parseChoice(o.filter.minSeverity); }},
});

// Their short forms look like options without a value: "--csv LOG" beside "--json LOG".
constexpr auto WRITERS = std::to_array<std::string_view>(
    {"csv-output", "yaml-output", "html-report", "markdown-report", "stats-json", "dump-config"});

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
    if (entry == OPTIONS.end()) throw std::runtime_error("Invalid option. Use -h for help.");
    if (!entry->apply) {
      usage(argv[0]);
      return std::nullopt;
    }
    if (optarg && optarg != argv[optind - 1]) { // "-json" is "-j -s -o n" for getopt_long
      std::string_view word = argv[optind - 1];
      word = word.substr(1, word.find('=') - 1);
      if (std::ranges::contains(OPTIONS, word, &Option::name))
        throw std::runtime_error("'-" + std::string(word) + "' needs two dashes, '--" + std::string(word) + "'");
    }
    try {
      if (optarg && *optarg == '\0') throw std::runtime_error("Value cannot be empty");
      if (optarg == argv[optind - 1] && std::ranges::contains(WRITERS, entry->name)) {
        const std::string_view typed = argv[optind - 2]; // getopt_long completes a shortened name
        if (typed.substr(2) != entry->name)
          throw std::runtime_error("'" + std::string(typed) + "' is not the full name, and this option writes to '" + optarg + "'");
      }
      if (replay && entry->firstPassOnly)
        continue; // added below from the first pass, so that no file is read twice
      entry->apply(opt);
    } catch (const std::exception& e) {
      const auto name = longIndex >= 0 ? std::string("--") + entry->name
                                       : std::string("-") + entry->letter;
      throw std::runtime_error(name + ": " + e.what());
    }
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
