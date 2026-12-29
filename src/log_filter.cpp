// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "log_filter.h"
#include "canonicalization.h"
#include "log_parser.h"
#include "parsers/i_parser.h"
#include "time_utils.h"
#include <algorithm>
#include <charconv>
#include <set>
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

// "valgrind -s" repeats each error below its count. Helgrind writes a rule and can write the locks of a race in between.
std::string_view repeatedType(const LogEntry& entry) {
  std::string_view lines = entry.rawContent;
  parsers::takeLine(lines);
  while (!lines.empty()) {
    const auto prefix = LogParser::splitPrefix(parsers::takeLine(lines));
    if (prefix && prefix->indent <= 1 && !prefix->content.starts_with("---") && !prefix->standaloneThread()) {
      return canonicalization::trim_view(prefix->content);
    }
  }
  return {};
}

Headline classifyHeadline(const LogEntry& entry) {
  constexpr std::pair<std::string_view, Kind> prefixes[] = {
      {"Invalid read", Kind::Addr}, {"Invalid write", Kind::Addr},
      {"Use of uninitialised value", Kind::Value}, {"Conditional jump", Kind::Cond},
      {"Syscall param ", Kind::Param}, {"Invalid free", Kind::Free}, {"Mismatched free", Kind::Free},
      {"Source and destination overlap", Kind::Overlap}, {"Jump to the invalid address", Kind::Jump},
      {"Illegal memory pool address", Kind::Mempool}, {"Open ", Kind::FdNotClosed},
  };
  const std::string_view text = entry.isRepeated() ? repeatedType(entry) : entry.errorType;
  for (const auto& [prefix, kind] : prefixes) {
    if (text.starts_with(prefix)) return {kind, text.substr(prefix.size())};
  }
  if (text.starts_with("Mismatched ")) { // of new/delete or new[]/delete[]
    return {text.contains(" alignment ") ? Kind::AlignMismatch : Kind::SizeMismatch, text};
  }
  if (text.starts_with("File descriptor ")) {
    return {text.ends_with(" is already closed") ? Kind::FdBadClose : Kind::FdBadUse, text};
  }
  constexpr std::pair<std::string_view, Kind> phrases[] = {
      {"alignment value: ", Kind::BadAlign}, // also "Invalid size value: 17 alignment value: 16"
      {"() invalid size value: ", Kind::BadSize}, {"Unsafe allocation with size of zero", Kind::BadSize},
      {"() with size 0", Kind::ReallocZero}, // since 3.27 also of reallocarray()
      {" has a fishy (possibly negative) value", Kind::FishyValue},
      {" found during client check request", Kind::User},
  };
  for (const auto& [phrase, kind] : phrases) {
    if (text.contains(phrase)) return {kind, text};
  }
  if (text.contains(" blocks are ")) return {Kind::Leak, text}; // LeakSanitizer counts "object(s)"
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
    case Kind::User:
    case Kind::Mempool:
    case Kind::FdBadClose:
    case Kind::FdBadUse:
    case Kind::FdNotClosed:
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
      if (!pattern.mangledName.empty()) {
        return frame.function == pattern.text || frame.function == pattern.mangledName;
      }
      return !frame.function.empty() && frame.function != "???" &&
             matchesGlob(pattern.text, frame.function);
    case FramePattern::Kind::Object:
      return location.starts_with("in ") && location.size() > 3 &&
             matchesGlob(pattern.text, location.substr(3));
    case FramePattern::Kind::Source: {
      const auto [file, line] = frame.fileAndLine();
      if (file.empty() || location.starts_with("in ")) return false;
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

std::vector<std::regex> compile(const std::vector<std::string>& patterns, const char* where) {
  std::vector<std::regex> regexes;
  for (const auto& pattern : patterns) {
    // The search finds a match anywhere, but ".*" at the start makes it try every place of a long line again.
    const bool anywhere = pattern.starts_with(".*") && pattern.find_first_of("?*+{", 2) != 2;
    try {
      regexes.emplace_back(anywhere ? pattern.substr(2) : pattern, std::regex::optimize);
    } catch (const std::regex_error& e) {
      throw std::runtime_error("Invalid regex '" + pattern + "' (" + where + "): " + e.what());
    }
  }
  return regexes;
}
} // namespace

LogFilter::LogFilter(const FilterConfig& cfg) : config(cfg) {
  const auto checkConflict = [](const char* kind, const auto& include, const auto& exclude) {
    const std::set included(include.begin(), include.end());
    for (auto id : exclude) {
      if (included.contains(id)) {
        throw std::runtime_error(std::string("Conflict: ") + kind + " " + std::to_string(id) +
                                 " is both included and excluded.");
      }
    }
  };
  checkConflict("PID", cfg.includePids, cfg.excludePids);
  checkConflict("Thread", cfg.includeThreads, cfg.excludeThreads);

  const auto checkTime = [](const auto& time, const char* name) {
    // The comparison reads only the time in front and would silently drop the rest.
    if (time && !time_utils::timestampToMsSafe(*time)) {
      throw std::runtime_error("Invalid time '" + *time + "' (" + name + "): use MM:SS, HH:MM:SS or DD:HH:MM:SS, "
                               "with optional fractional seconds");
    }
  };
  checkTime(cfg.timeAfter, "--after, timeAfter");
  checkTime(cfg.timeBefore, "--before, timeBefore");
  if (cfg.timeAfter && cfg.timeBefore && time_utils::isBefore(*cfg.timeBefore, *cfg.timeAfter))
    throw std::runtime_error("--after (timeAfter) is later than --before (timeBefore)");

  stackRegexes = compile(cfg.excludeStackPatterns, "--exclude-stack, exclude.stack");
  includeStackRegexes = compile(cfg.includeStackPatterns, "--include-stack, include.stack");
  excludeTypesRegexes = compile(cfg.excludeTypesRegex, "--exclude-type-rx, exclude.typesRegex");
  includeTypesRegexes = compile(cfg.includeTypesRegex, "--include-type-rx, include.typesRegex");
  excludeFunctionsRegexes = compile(cfg.excludeFunctionsRegex, "--exclude-function-rx, exclude.functionsRegex");
  includeFunctionsRegexes = compile(cfg.includeFunctionsRegex, "--include-function-rx, include.functionsRegex");
}

bool LogFilter::isSuppressed(const LogEntry& entry) const {
  if (config.suppressionRules.empty()) return false;

  const auto stack = entry.firstStack();
  if (stack.empty()) return false;

  const auto headline = classifyHeadline(entry);
  return std::ranges::any_of(config.suppressionRules, [&](const SuppressionRule& rule) {
    return !rule.frames.empty() && matchesKind(rule, headline) && matchesStack(rule.frames, stack);
  });
}

bool LogFilter::keepsProcess(const LogEntry& entry) const {
  const auto matches = [&](const auto& pids) { return entry.pid != 0 && std::ranges::contains(pids, entry.pid); };
  return !matches(config.excludePids) && (config.includePids.empty() || matches(config.includePids));
}

bool LogFilter::shouldKeep(const LogEntry& entry) const {
  if (!keepsProcess(entry) || isSuppressed(entry)) return false;

  using std::ranges::any_of;
  using Frame = LogEntry::StackFrame;
  const auto threadMatches = [&](const auto& threads) {
    return entry.tid && std::ranges::contains(threads, *entry.tid);
  };
  const auto sourceMatches = [&](const auto& paths) {
    return any_of(paths, [&](const auto& path) {
      return any_of(entry.stackFrames, [&](std::string_view location) { return location.contains(path); },
                    &Frame::location);
    });
  };
  const auto typeMatches = [](std::string_view text, const auto& types, const auto& regexes) {
    return any_of(types, [&](std::string_view type) { return text.contains(type); }) ||
           any_of(regexes, [&](const auto& re) { return std::regex_search(text.begin(), text.end(), re); });
  };
  const auto functionMatches = [&](const auto& names, const auto& regexes) {
    return any_of(names, [&](const auto& name) {
      return any_of(entry.stackFrames, [&](std::string_view fn) { return fn.contains(name); }, &Frame::function);
    }) || any_of(regexes, [&](const auto& re) {
      return any_of(entry.stackFrames, [&](const auto& fn) { return std::regex_search(fn, re); }, &Frame::function);
    });
  };
  const auto stackMatches = [&](const auto& regexes) {
    return any_of(regexes, [&](const auto& re) {
      return any_of(entry.stackTrace, [&](const auto& line) { return std::regex_search(line, re); });
    });
  };

  if (threadMatches(config.excludeThreads) ||
      sourceMatches(config.excludeSourcePaths) ||
      typeMatches(entry.errorType, config.excludeTypes, excludeTypesRegexes) ||
      (entry.isRepeated() && typeMatches(repeatedType(entry), config.excludeTypes, excludeTypesRegexes)) ||
      functionMatches(config.excludeFunctions, excludeFunctionsRegexes) || stackMatches(stackRegexes)) {
    return false;
  }

  if (config.timeAfter || config.timeBefore) {
    if (!entry.timestamp) return false;
    const auto& ts = *entry.timestamp;
    if (config.timeAfter && time_utils::isBefore(ts, *config.timeAfter)) return false;
    if (config.timeBefore && time_utils::isBefore(*config.timeBefore, ts)) return false;
  }

  if (config.minSeverity != LogEntry::Severity::Unknown && entry.getSeverity() > config.minSeverity) {
    return false; // the enum runs from most to least severe
  }

  // Any pattern can match within a category. Every active category must match.
  return (config.includeThreads.empty() || threadMatches(config.includeThreads)) &&
         (config.includeSourcePaths.empty() || sourceMatches(config.includeSourcePaths)) &&
         ((config.includeTypes.empty() && includeTypesRegexes.empty()) ||
          typeMatches(entry.errorType, config.includeTypes, includeTypesRegexes)) &&
         ((config.includeFunctions.empty() && includeFunctionsRegexes.empty()) ||
          functionMatches(config.includeFunctions, includeFunctionsRegexes)) &&
         (includeStackRegexes.empty() || stackMatches(includeStackRegexes));
}
