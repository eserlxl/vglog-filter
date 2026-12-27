#pragma once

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

    [[nodiscard]] std::pair<std::string_view, std::string_view> fileAndLine() const;

    // A frame of Valgrind's replacement functions or of the sanitizer runtime.
    [[nodiscard]] bool isToolInternal() const;
  };
  std::vector<StackFrame> stackFrames;
  size_t firstStackSize = 0; // Zero means all frames.

  // The error type without the numbers of a leak: "8 bytes in 1 blocks are definitely lost in loss record 1 of 2"
  // is "definitely lost". Two errors at one place are the same only when their kinds are the same.
  // The number and the name of a file belong to one run: "Open file descriptor 4: /tmp/a.txt", "Open AF_UNIX socket 9",
  // "File descriptor 4: /tmp/a.txt is already closed", "File descriptor 4 was closed already".
  [[nodiscard]] std::string kind() const {
    if (errorType.starts_with("Open "))
      return errorType.substr(0, errorType.find_last_not_of("0123456789", errorType.find(':') - 1));
    constexpr std::string_view descriptor = "File descriptor", closed = " already closed";
    if (errorType.starts_with(descriptor)) {
      const auto rest = errorType.ends_with(closed) ? errorType.size() - closed.size()
                                                    : errorType.find(' ', descriptor.size() + 1);
      return std::string(errorType).erase(descriptor.size(), rest - descriptor.size());
    }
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
                                      std::string_view locationPattern = "") const;

  // Iteration 2 Extensions
  [[nodiscard]] bool involvesSourceFile(std::string_view filename) const {
    return hasFrameMatching("", filename);
  }

  // The place of the error: the first frame of the program, behind the tool's own frames and those of the C and
  // C++ library and of system libraries. Without such a frame the first one behind the tool, nullptr without frames.
  [[nodiscard]] const StackFrame* getPrimaryFrame() const;
  // Semantic Helpers
  [[nodiscard]] bool isLeak() const {
    return matchesErrorType("ly lost") || matchesErrorType("Direct leak") ||
           matchesErrorType("Indirect leak");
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

  // valgrind -s repeats every error, which is already counted, below such a line.
  [[nodiscard]] bool isRepeated() const { return matchesErrorType(" errors in context "); }

  // False for the banner, the summaries and other text of the tool.
  [[nodiscard]] bool isError() const { return getSeverity() != Severity::Unknown; }

  [[nodiscard]] Severity getSeverity() const;

    bool operator==(const LogEntry& other) const {
        return signature == other.signature &&
               timestamp == other.timestamp &&
               pid == other.pid &&
               tid == other.tid &&
               errorType == other.errorType &&
               stackTrace == other.stackTrace &&
               rawContent == other.rawContent;
    }
};
