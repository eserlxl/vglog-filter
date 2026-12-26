#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

/**
 * @brief Represents a single parsed Valgrind error entry.
 *
 * This structure holds both the raw content for faithful reproduction
 * and structured metadata for advanced filtering and analysis.
 */
struct LogEntry {
  /// Full original text block (including header and stack traces)
  std::string rawContent;

  /// Deduplication signature (usually based on stack semantics)
  std::string signature;

  /// The type of error (e.g., "Invalid read of size 4")
  std::string errorType;

  /// Process ID extracted from the Valgrind marker "==PID=="
  int32_t pid = 0;

  /// Individual stack frames extracted from the block
  std::vector<std::string> stackTrace;

  /// Source line number where this block started in the input stream
  size_t lineNumber = 0;

  /// Thread ID if present (e.g. from "Thread 1:")
  std::optional<int32_t> tid;

  /// Timestamp if present (e.g. from "==PID== 01:23:45")
  std::optional<std::string> timestamp;

  /// Source code context lines (if file read enabled)
  std::vector<std::string> sourceContext;

  struct StackFrame {
    std::string raw;
    std::string address;
    std::string function;
    std::string location;

    [[nodiscard]] std::pair<std::string_view, std::string_view> fileAndLine() const {
      const std::string_view loc = location;
      std::string_view line;
      size_t end = loc.size();
      for (int i = 0; i < 2; ++i) {
        const auto prefix = loc.substr(0, end);
        const auto colon = prefix.find_last_not_of("0123456789");
        if (colon == std::string_view::npos || prefix[colon] != ':' || colon + 1 == end) {
          break;
        }
        line = prefix.substr(colon + 1);
        end = colon;
      }
      return {loc.substr(0, end), line};
    }

    // A frame of Valgrind's replacement functions or of the sanitizer runtime.
    [[nodiscard]] bool isToolInternal() const {
      constexpr std::string_view marks[] = {
          "vg_replace_", "vgpreload_", "/libasan.so", "/liblsan.so", "libclang_rt.",
          "/asan/asan_", "/lsan/lsan_", "/sanitizer_common/sanitizer_"};
      if (std::ranges::any_of(marks, [this](std::string_view mark) {
            return location.find(mark) != std::string::npos;
          })) {
        return true;
      }

      // Without a source file: a run time linked into the program, or a C library without debug information.
      if (!location.starts_with("in ")) return false;
      constexpr std::string_view names[] = {
          "malloc", "calloc", "realloc", "reallocarray", "free", "posix_memalign",
          "aligned_alloc", "memalign", "valloc", "strlen", "strnlen", "strcpy", "strncpy",
          "strcat", "strncat", "strcmp", "strncmp", "strcasecmp", "strncasecmp", "strchr",
          "strrchr", "strstr", "strdup", "strndup", "memcpy", "memmove", "memset", "memcmp",
          "memchr", "printf", "fprintf", "sprintf", "snprintf", "vprintf", "vfprintf",
          "vsprintf", "vsnprintf", "read", "write", "fread", "fwrite"};
      constexpr std::string_view prefixes[] = {
          "operator new", "operator delete", "__asan_", "__lsan_", "__interceptor_",
          "___interceptor_", "__sanitizer_"};
      return std::ranges::contains(names, std::string_view{function}) ||
             std::ranges::any_of(prefixes, [this](std::string_view prefix) {
               return function.starts_with(prefix);
             });
    }
  };
  std::vector<StackFrame> stackFrames;

  // The error type without the numbers of a leak: "8 bytes in 1 blocks are definitely lost in loss record 1 of 2"
  // is "definitely lost". Two errors at one place are the same only when their kinds are the same.
  [[nodiscard]] std::string kind() const {
    constexpr std::string_view start = " blocks are ";
    const auto begin = errorType.find(start), end = errorType.find(" in loss record ");
    if (begin == std::string::npos || end == std::string::npos) return errorType;
    return errorType.substr(begin + start.size(), end - begin - start.size());
  }

  /**
   * @brief Checks if the error type matches a pattern (substring).
   */
  [[nodiscard]] bool matchesErrorType(std::string_view typePattern) const {
    return errorType.find(typePattern) != std::string::npos;
  }

  /**
   * @brief Checks if any stack frame matches the given patterns.
   * @param functionPattern Substring to find in function name (if non-empty)
   * @param locationPattern Substring to find in location/file (if non-empty)
   * @return true if both patterns (when provided) match in the SAME frame.
   */
  /**
   * @brief Checks if any stack frame satisfies the given predicate.
   * @param predicate A callable that takes a const StackFrame& and returns bool.
   * @return true if predicate returns true for any frame.
   */
  template <typename Predicate>
  [[nodiscard]] bool hasFrame(Predicate predicate) const {
    for (const auto& frame : stackFrames) {
      if (predicate(frame)) {
        return true;
      }
    }
    return false;
  }

  /**
   * @brief Checks if any stack frame matches the given patterns.
   * @param functionPattern Substring to find in function name (if non-empty)
   * @param locationPattern Substring to find in location/file (if non-empty)
   * @return true if both patterns (when provided) match in the SAME frame.
   */
  [[nodiscard]] bool hasFrameMatching(std::string_view functionPattern,
                                      std::string_view locationPattern = "") const {
    return hasFrame([&](const StackFrame& frame) {
      bool funcMatch =
          functionPattern.empty() || frame.function.find(functionPattern) != std::string::npos;
      bool locMatch =
          locationPattern.empty() || frame.location.find(locationPattern) != std::string::npos;
      return funcMatch && locMatch;
    });
  }

  // Iteration 2 Extensions
  [[nodiscard]] bool involvesSourceFile(std::string_view filename) const {
    return hasFrameMatching("", filename);
  }

  [[nodiscard]] std::vector<std::string> getUniqueFiles() const {
    std::vector<std::string> files;
    for (const auto& frame : stackFrames) {
      if (!frame.location.empty()) {
        // extract filename from location if needed, but location usually is "file:line"
        // for now just return the location string
        files.push_back(frame.location);
      }
    }
    return files;
  }

  /**
   * @brief Returns the first stack frame outside Valgrind and sanitizer runtime code,
   * or the first frame when every frame is internal, or nullptr when there are no frames.
   */
  [[nodiscard]] const StackFrame* getPrimaryFrame() const {
    for (const auto& frame : stackFrames) {
      if (!frame.isToolInternal()) {
        return &frame;
      }
    }
    return stackFrames.empty() ? nullptr : &stackFrames.front();
  }
  // Semantic Helpers
  [[nodiscard]] bool isLeak() const {
    return matchesErrorType("lost") || matchesErrorType("Direct leak") ||
           matchesErrorType("Indirect leak");
  }

  [[nodiscard]] bool isInvalidAccess() const {
    return matchesErrorType("Invalid read") || matchesErrorType("Invalid write");
  }

  [[nodiscard]] bool isUninitialized() const {
    return matchesErrorType("uninitialised") || matchesErrorType("Uninitialised");
  }

  [[nodiscard]] bool hasThreadInfo() const {
    return tid.has_value();
  }

  enum class Severity { High, Medium, Low, Unknown }; // most severe first

  [[nodiscard]] static std::optional<Severity> parseSeverity(std::string_view name) {
      for (auto s : {Severity::High, Severity::Medium, Severity::Low})
          if (name == severityName(s)) return s;
      return std::nullopt;
  }

  [[nodiscard]] static constexpr std::string_view severityName(Severity s) {
      switch (s) {
          case Severity::High: return "High";
          case Severity::Medium: return "Medium";
          case Severity::Low: return "Low";
          case Severity::Unknown: break;
      }
      return "Unknown";
  }

  // False for the banner, the summaries and other text of the tool.
  [[nodiscard]] bool isError() const { return getSeverity() != Severity::Unknown; }

  [[nodiscard]] Severity getSeverity() const {
      if (matchesErrorType(" errors in context "))
          return Severity::Unknown; // valgrind -s repeats an error that is already counted
      for (auto high : {"Invalid read", "Invalid write", "Invalid free", "Mismatched ",
                        "Jump to the invalid address", "Source and destination overlap",
                        "ninitialised value(s)", "Use of uninitialised", "ninitialised byte",
                        "unaddressable", "Process terminating", "ThreadSanitizer"})
          if (matchesErrorType(high)) return Severity::High;
      if (rawContent.find("ERROR: AddressSanitizer:") != std::string::npos)
          return Severity::High;
      if (isLeak() || matchesErrorType("Leak"))
          return Severity::Medium;
      if (matchesErrorType("still reachable"))
          return Severity::Low;
      if (!stackFrames.empty())
          return Severity::High;
      return Severity::Unknown;
  }

    bool operator==(const LogEntry& other) const {
        return signature == other.signature &&
               timestamp == other.timestamp &&
               pid == other.pid &&
               tid == other.tid &&
               errorType == other.errorType &&
               stackTrace == other.stackTrace &&
               rawContent == other.rawContent;
    }
    
    // Explicit inequality for strict compliance
    bool operator!=(const LogEntry& other) const {
        return !(*this == other);
    }
};


