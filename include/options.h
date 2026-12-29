// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#pragma once

#include <cstdint>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

inline constexpr int DEFAULT_DEPTH = 1;
inline constexpr auto DEFAULT_MARKER = std::string_view{"Successfully downloaded debug"};
inline constexpr auto VERSION_STRING = VGLOG_FILTER_VERSION;

#include "filter_config.h"

enum class SanitizerType { Auto, Valgrind, Asan };
enum class ColorMode { Auto, Always, Never };

struct RotationConfig {
  size_t rotateSizeMb = 0;
  size_t rotateBackups = 1;
};

struct Options {
  int depth = DEFAULT_DEPTH;
  bool trim = true;
  bool scrubRaw = true;
  bool showProgress = false;
  bool monitorMemory = false;
  std::vector<std::string> markers;
  std::string filename;
  std::string outputFile;
  bool jsonOutput = false;
  bool jsonArray = false;
  bool detailedJson = false;
  bool detailedStats = false;
  bool strictMode = false;
  bool verbose = false;

  enum class StatsFormat : std::uint8_t { text, json };
  StatsFormat statsFormat = StatsFormat::text;
  std::string dumpConfig; // Empty if disabled
  std::string statsFile;
  std::string configFile;
  FilterConfig cliFilter; // filter before configFile was applied; a reload starts from it
  ColorMode colorMode = ColorMode::Auto;
  bool githubActions = false;
  bool version = false;
  std::string htmlReport;
  std::string markdownReport;
  std::string csvOutput;
  std::string yamlOutput;
  std::string diffBaseline;
  bool failOnNew = false;
  bool uniqueOutput = false;
  int contextLines = 0;
  size_t jobs = 1;
  std::vector<std::string> inputFiles;
  SanitizerType sanitizerType = SanitizerType::Auto;
  FilterConfig filter;
  RotationConfig rotation;

  /**
   * @brief Validates the configuration.
   * @throws std::runtime_error if invalid.
   */
  void validate() const;

  void dump(std::ostream& out) const;
};

constexpr auto& namesOf(ColorMode) {
  static constexpr std::pair<std::string_view, ColorMode> names[] = {
      {"auto", ColorMode::Auto}, {"always", ColorMode::Always}, {"never", ColorMode::Never}};
  return names;
}

constexpr auto& namesOf(SanitizerType) {
  static constexpr std::pair<std::string_view, SanitizerType> names[] = {
      {"auto", SanitizerType::Auto}, {"valgrind", SanitizerType::Valgrind}, {"asan", SanitizerType::Asan}};
  return names;
}

constexpr auto& namesOf(Options::StatsFormat) {
  static constexpr std::pair<std::string_view, Options::StatsFormat> names[] = {
      {"text", Options::StatsFormat::text}, {"json", Options::StatsFormat::json}};
  return names;
}

constexpr auto& namesOf(LogEntry::Severity) {
  using enum LogEntry::Severity;
  static constexpr std::pair<std::string_view, LogEntry::Severity> names[] = {
      {"", Unknown}, {LogEntry::severityName(Low), Low}, {LogEntry::severityName(Medium), Medium},
      {LogEntry::severityName(High), High}};
  return names;
}

[[nodiscard]] constexpr bool parseEnum(std::string_view text, auto& field) {
  for (const auto& [name, value] : namesOf(field)) {
    if (text != name) continue;
    field = value;
    return true;
  }
  return false;
}

std::string enumChoices(auto field, bool allowEmpty) {
  std::string choices = "one of";
  for (const auto& [name, value] : namesOf(field)) {
    if (allowEmpty || !name.empty()) choices.append(" \"").append(name).append("\"");
  }
  return choices;
}

void usage(const char* prog);
