// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "log_filter.h"
#include "time_utils.h"
#include <algorithm>
#include <charconv>
#include <span>
#include <stdexcept>

namespace {
using Kind = SuppressionRule::Kind;
using LeakKind = SuppressionRule::LeakKind;
using FramePattern = SuppressionRule::FramePattern;

struct Headline {
  Kind kind;
  std::string_view detail;
};

Headline classifyHeadline(const LogEntry& entry) {
  constexpr std::pair<std::string_view, Kind> prefixes[] = {
      {"Invalid read", Kind::Addr}, {"Invalid write", Kind::Addr},
      {"Use of uninitialised value", Kind::Value}, {"Conditional jump", Kind::Cond},
      {"Syscall param ", Kind::Param}, {"Invalid free", Kind::Free}, {"Mismatched free", Kind::Free},
      {"Source and destination overlap", Kind::Overlap}, {"Jump to the invalid address", Kind::Jump},
  };
  const std::string_view text = entry.errorType;
  for (const auto& [prefix, kind] : prefixes) {
    if (text.starts_with(prefix)) return {kind, text.substr(prefix.size())};
  }
  if (text.starts_with("Mismatched ")) { // of new/delete or new[]/delete[]
    return {text.contains(" alignment ") ? Kind::AlignMismatch : Kind::SizeMismatch, text};
  }
  constexpr std::pair<std::string_view, Kind> phrases[] = {
      {"alignment value: ", Kind::BadAlign}, // also "Invalid size value: 17 alignment value: 16"
      {"() invalid size value: ", Kind::BadSize},
      {"realloc() with size 0", Kind::ReallocZero},
      {" has a fishy (possibly negative) value", Kind::FishyValue},
  };
  for (const auto& [phrase, kind] : phrases) {
    if (text.contains(phrase)) return {kind, text};
  }
  if (entry.isLeak() || text.contains("still reachable")) return {Kind::Leak, text};
  return {Kind::Unknown, {}};
}

bool matchesLeakKind(std::string_view headline, LeakKind kind) {
  switch (kind) {
    case LeakKind::Definite: return headline.contains("definitely lost");
    case LeakKind::Indirect: return headline.contains("indirectly lost");
    case LeakKind::Possible: return headline.contains("possibly lost");
    case LeakKind::Reachable: return headline.contains("still reachable");
  }
  return false;
}

bool matchesSize(std::string_view detail, int size) {
  constexpr std::string_view prefix = " of size ";
  if (!detail.starts_with(prefix)) return false;
  detail.remove_prefix(prefix.size());
  const auto end = detail.data() + detail.size();
  int actual = 0;
  const auto [ptr, ec] = std::from_chars(detail.data(), end, actual);
  return ec == std::errc{} && actual == size && (ptr == end || *ptr == ' ' || *ptr == '\t');
}

bool matchesKind(const SuppressionRule& rule, const Headline& headline) {
  if (rule.kind != headline.kind) return false;
  switch (rule.kind) {
    case Kind::Leak:
      return rule.leakKinds.empty() || std::ranges::any_of(rule.leakKinds, [&](LeakKind kind) {
        return matchesLeakKind(headline.detail, kind);
      });
    case Kind::Value:
    case Kind::Addr:
      return matchesSize(headline.detail, rule.size);
    case Kind::Param:
      return !rule.parameter.empty() && headline.detail.starts_with(rule.parameter) &&
             (headline.detail.size() == rule.parameter.size() ||
              headline.detail[rule.parameter.size()] == ' ');
    case Kind::FishyValue:
      return headline.detail.starts_with(rule.parameter);
    case Kind::Cond:
    case Kind::Free:
    case Kind::Overlap:
    case Kind::Jump:
    case Kind::SizeMismatch:
    case Kind::AlignMismatch:
    case Kind::BadSize:
    case Kind::BadAlign:
    case Kind::ReallocZero:
      return true;
    case Kind::Unknown:
      return false;
  }
  return false;
}

bool matchesGlob(std::string_view pattern, std::string_view text) {
  size_t patternIndex = 0;
  size_t textIndex = 0;
  size_t star = pattern.npos;
  size_t retry = 0;
  while (textIndex < text.size()) {
    if (patternIndex < pattern.size() && pattern[patternIndex] == '*') {
      star = patternIndex++;
      retry = textIndex;
    } else if (patternIndex < pattern.size() &&
               (pattern[patternIndex] == '?' || pattern[patternIndex] == text[textIndex])) {
      ++patternIndex;
      ++textIndex;
    } else if (star != pattern.npos) {
      patternIndex = star + 1;
      textIndex = ++retry;
    } else {
      return false;
    }
  }
  return pattern.find_first_not_of('*', patternIndex) == pattern.npos;
}

bool matchesFrame(const FramePattern& pattern, const LogEntry::StackFrame& frame) {
  const std::string_view location = frame.location;
  // Valgrind knows the function and the object of every frame, the log names only one of them or neither.
  if (pattern.text == "*" && pattern.kind != FramePattern::Kind::Source) return true;
  switch (pattern.kind) {
    case FramePattern::Kind::Function:
      if (pattern.demangled) {
        return frame.function == pattern.text || frame.function == pattern.mangledName;
      }
      return !frame.function.empty() && frame.function != "???" &&
             matchesGlob(pattern.text, frame.function);
    case FramePattern::Kind::Object:
      return location.starts_with("in ") && location.size() > 3 &&
             matchesGlob(pattern.text, location.substr(3));
    case FramePattern::Kind::Source: {
      if (location.empty() || location.starts_with("in ")) return false;
      const auto [file, line] = frame.fileAndLine();
      const auto fileWithLine = location.substr(0, file.size() + 1 + line.size());
      if (pattern.text == file || pattern.text == fileWithLine) return true;

      const auto slash = file.rfind('/');
      const auto base = slash == file.npos ? 0 : slash + 1;
      return base < file.size() &&
             (matchesGlob(pattern.text, file.substr(base)) ||
              matchesGlob(pattern.text, fileWithLine.substr(base)));
    }
    case FramePattern::Kind::Ellipsis:
      return false;
  }
  return false;
}

bool matchesStack(const std::vector<FramePattern>& patterns,
                  std::span<const LogEntry::StackFrame> stack) {
  size_t patternIndex = 0;
  size_t frameIndex = 0;
  size_t ellipsis = patterns.size();
  size_t retry = 0;
  while (patternIndex < patterns.size()) {
    if (patterns[patternIndex].kind == FramePattern::Kind::Ellipsis) {
      ellipsis = patternIndex++;
      retry = frameIndex;
    } else if (frameIndex < stack.size() && matchesFrame(patterns[patternIndex], stack[frameIndex])) {
      ++patternIndex;
      ++frameIndex;
    } else if (ellipsis != patterns.size() && retry < stack.size()) {
      patternIndex = ellipsis + 1;
      frameIndex = ++retry;
    } else {
      return false;
    }
  }
  return true;
}
} // namespace

LogFilter::LogFilter(const FilterConfig& cfg) : config(cfg) {
  if (const auto errors = config.validate(); !errors.empty()) {
    throw std::runtime_error(errors.front());
  }

  // Pre-compile regexes
  for (const auto& time : {config.timeAfter, config.timeBefore}) {
    // The comparison ignores anything around HH:MM:SS, so a date would be dropped silently.
    if (time && (time_utils::normalizeTimestamp(*time) != *time ||
                 !time_utils::timestampToMsSafe(*time))) {
      throw std::runtime_error("Invalid time (expected HH:MM:SS[.mmm]): " + *time);
    }
  }
  try {
    for (const auto& pat : config.excludeStackPatterns) {
      stackRegexes.emplace_back(pat, std::regex::optimize);
    }
    for (const auto& pat : config.includeStackPatterns) {
      includeStackRegexes.emplace_back(pat, std::regex::optimize);
    }
    for (const auto& pat : config.excludeTypesRegex) {
      excludeTypesRegexes.emplace_back(pat, std::regex::optimize);
    }
    for (const auto& pat : config.includeTypesRegex) {
      includeTypesRegexes.emplace_back(pat, std::regex::optimize);
    }
    for (const auto& pat : config.excludeFunctionsRegex) {
      excludeFunctionsRegexes.emplace_back(pat, std::regex::optimize);
    }
    for (const auto& pat : config.includeFunctionsRegex) {
      includeFunctionsRegexes.emplace_back(pat, std::regex::optimize);
    }
  } catch (const std::regex_error& e) {
    throw std::runtime_error("Invalid regex in stack patterns: " + std::string(e.what()));
  }
}

bool LogFilter::isSuppressed(const LogEntry& entry) const {
  if (config.suppressionRules.empty()) return false;

  // Later stacks can describe a related allocation or origin.
  size_t count = 0;
  while (count < entry.stackFrames.size() && count < entry.stackTrace.size() &&
         entry.stackFrames[count].raw == entry.stackTrace[count]) {
    ++count;
  }
  if (count == 0) return false;

  const auto headline = classifyHeadline(entry);
  const auto stack = std::span(entry.stackFrames).first(count);
  return std::ranges::any_of(config.suppressionRules, [&](const SuppressionRule& rule) {
    return !rule.frames.empty() && matchesKind(rule, headline) && matchesStack(rule.frames, stack);
  });
}

bool LogFilter::shouldKeep(const LogEntry& entry) const {
  if (isSuppressed(entry)) return false;

  // Exclude Types
  for (const auto& ex : config.excludeTypes) {
    if (entry.errorType.find(ex) != std::string::npos) {
      return false;
    }
  }
  for (const auto& re : excludeTypesRegexes) {
    if (std::regex_search(entry.errorType, re)) {
      return false;
    }
  }

  // Stack Regex Filter (Exclude)
  if (!stackRegexes.empty()) {
    for (const auto& re : stackRegexes) {
      for (const auto& frame : entry.stackTrace) {
        if (std::regex_search(frame, re)) {
          return false;
        }
      }
    }
  }

  // Thread Filter (Exclude)
  if (entry.tid.has_value()) {
    for (auto t : config.excludeThreads) {
      if (t == *entry.tid) {
        return false;
      }
    }
  }

  // PID Filter (Exclude) - Iteration 1
  if (entry.pid != 0) {
    for (auto p : config.excludePids) {
      if (p == entry.pid)
        return false;
    }
  }

  // Path Filter (Structured Stack Exclude)
  if (!config.excludeSourcePaths.empty()) {
    for (const auto& path : config.excludeSourcePaths) {
      if (entry.involvesSourceFile(path)) {
        return false;
      }
    }
  }

  // Function Name Exclusion
  if (!config.excludeFunctions.empty()) {
    for (const auto& func : config.excludeFunctions) {
      if (entry.hasFrameMatching(func)) {
        return false;
      }
    }
  }
  if (!excludeFunctionsRegexes.empty()) {
    for (const auto& re : excludeFunctionsRegexes) {
      bool match = entry.hasFrame(
          [&](const LogEntry::StackFrame& frame) { return std::regex_search(frame.function, re); });
      if (match)
        return false;
    }
  }

  // Time Filter (Iteration 1)
  if (config.timeAfter.has_value() || config.timeBefore.has_value()) {
    if (!entry.timestamp.has_value()) {
      return false; // Strict
    }
    const auto& ts = *entry.timestamp;
    if (config.timeAfter.has_value() && time_utils::isBefore(ts, *config.timeAfter)) {
      return false;
    }
    if (config.timeBefore.has_value() && time_utils::isAfter(ts, *config.timeBefore)) {
      return false;
    }
  }

  if (config.minSeverity != LogEntry::Severity::Unknown && entry.getSeverity() > config.minSeverity) {
    return false; // the enum runs from most to least severe
  }

  // Include-Only Logic (OR logic within category, AND across categories)
  bool includesActive = !config.includeTypes.empty() || !config.includeFunctions.empty() ||
                        !config.includePids.empty() || !config.includeThreads.empty() ||
                        !config.includeStackPatterns.empty() || !includeTypesRegexes.empty() ||
                        !includeFunctionsRegexes.empty();
  if (includesActive) {

    // REWRITE Type check block to unify
    bool hasTypeIncludes = !config.includeTypes.empty() || !includeTypesRegexes.empty();
    if (hasTypeIncludes) {
      bool typeMatched = false;
      // Check scalar
      for (const auto& type : config.includeTypes) {
        if (entry.matchesErrorType(type)) {
          typeMatched = true;
          break;
        }
      }
      // Check regex if not yet matched
      if (!typeMatched) {
        for (const auto& re : includeTypesRegexes) {
          if (std::regex_search(entry.errorType, re)) {
            typeMatched = true;
            break;
          }
        }
      }
      if (!typeMatched) {
        return false;
      }
    }

    // Check Functions (Unified)
    bool hasFuncIncludes = !config.includeFunctions.empty() || !includeFunctionsRegexes.empty();
    if (hasFuncIncludes) {
      bool funcMatched = false;
      // Scalar
      for (const auto& func : config.includeFunctions) {
        if (entry.hasFrameMatching(func)) {
          funcMatched = true;
          break;
        }
      }
      // Regex
      if (!funcMatched) {
        for (const auto& re : includeFunctionsRegexes) {
          if (entry.hasFrame([&](const LogEntry::StackFrame& f) {
                return std::regex_search(f.function, re);
              })) {
            funcMatched = true;
            break;
          }
        }
      }
      if (!funcMatched)
        return false;
    }

    // Check PIDs
    if (!config.includePids.empty()) {
      bool matched = false;
      if (entry.pid != 0) {
        for (auto p : config.includePids) {
          if (p == entry.pid) {
            matched = true;
            break;
          }
        }
      }
      if (!matched) {
        return false;
      }
    }

    // Check Threads
    if (!config.includeThreads.empty()) {
      bool matched = false;
      if (entry.tid.has_value()) {
        for (auto t : config.includeThreads) {
          if (t == *entry.tid) {
            matched = true;
            break;
          }
        }
      }
      if (!matched) {
        return false;
      }
    }

    // Check Stack Patterns (Include)
    if (!includeStackRegexes.empty()) {
      bool matched = false;
      for (const auto& re : includeStackRegexes) {
        for (const auto& frame : entry.stackTrace) {
          if (std::regex_search(frame, re)) {
            matched = true;
            break;
          }
        }
        if (matched)
          break;
      }
      if (!matched) {
        return false;
      }
    }
  }

  // Source Path Inclusion (Iteration 1)
  if (!config.includeSourcePaths.empty()) {
    bool match = false;
    for (const auto& path : config.includeSourcePaths) {
      if (entry.involvesSourceFile(path)) {
        match = true;
        break;
      }
    }
    if (!match)
      return false;
  }

  return true;
}
