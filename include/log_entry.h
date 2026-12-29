#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct LogEntry {
  /// Entry text after colour removal, block assembly and optional address scrubbing.
  std::string rawContent;

  /// Deduplication signature (usually based on stack semantics)
  std::string signature;

  /// The type of error (e.g., "Invalid read of size 4")
  std::string errorType;

  /// Process ID extracted from the Valgrind marker "==PID=="
  int32_t pid = 0;

  /// Stack trace lines include Valgrind's notes. Only parsed frames appear in stackFrames.
  std::vector<std::string> stackTrace;
  bool notesOutsideStack = false; // of a sanitizer, for example "freed by thread T0 here:" between two stacks

  /// Thread ID if present (e.g. from "Thread 1:")
  std::optional<int32_t> tid;

  /// Timestamp if present (e.g. from "==PID== 01:23:45")
  std::optional<std::string> timestamp;

  /// Source code context lines (if file read enabled)
  std::vector<std::string> sourceContext;
  size_t errorLine = 0; // the index of the line of the error among them

  struct StackFrame {
    std::string raw;
    std::string address;
    std::string function;
    std::string location;

    [[nodiscard]] std::pair<std::string_view, std::string_view> fileAndLine() const;

    // A frame of Valgrind's replacement functions or of the sanitizer runtime.
    [[nodiscard]] bool isToolInternal() const;

    bool operator==(const StackFrame&) const = default;
  };
  std::vector<StackFrame> stackFrames;
  size_t firstStackSize = 0; // Zero means all frames.
  std::optional<size_t> primaryIndex; // For speed: the answer of getPrimaryFrame(). Set it when the frames are complete.

  // The stack of the error itself. The ones below it tell its history, such as where the memory was allocated.
  [[nodiscard]] std::span<const StackFrame> firstStack() const {
    return std::span(stackFrames).first(firstStackSize ? firstStackSize : stackFrames.size());
  }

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
    // "Process terminating with default action of signal 6 (SIGABRT): dumping core" depends on "ulimit -c".
    if (const auto dump = errorType.find(": dumping core"); dump != std::string::npos) return errorType.substr(0, dump);
    constexpr std::string_view start = " blocks are ";
    const auto begin = errorType.find(start), end = errorType.find(" in ", begin); // " in new loss record 1 of 2"
    if (end == std::string::npos) return errorType;
    return errorType.substr(begin + start.size(), end - begin - start.size());
  }

  /**
   * @brief Checks if the error type matches a pattern (substring).
   */
  [[nodiscard]] bool matchesErrorType(std::string_view typePattern) const {
    return errorType.find(typePattern) != std::string::npos;
  }

  // The place of the error: the first frame of the program, behind the tool's own frames and those of the C and
  // C++ library and of system libraries. Without such a frame the first one behind the tool, nullptr without frames.
  // caller: what called it, for an inlined lambda. This is a function of the program, one with its complete name if
  // there is one, or the part of the library that runs the lambda and holds its name.
  [[nodiscard]] const StackFrame* getPrimaryFrame(const StackFrame** caller = nullptr) const;

  // What a report shows below the type: the stack with its notes, or the whole text when the stack lacks them.
  [[nodiscard]] std::string details() const;

  // The source lines for a reader: "> " marks the line of the error, two blanks stand in front of the others.
  [[nodiscard]] std::vector<std::string> markedContext() const;

  // Semantic Helpers
  [[nodiscard]] bool isLeak() const {
    return matchesErrorType("ly lost") || matchesErrorType("Direct leak") ||
           matchesErrorType("Indirect leak");
  }

  enum class Severity { High, Medium, Low, Unknown }; // most severe first

  [[nodiscard]] static constexpr std::string_view severityName(Severity s) {
      switch (s) {
          case Severity::High: return "High";
          case Severity::Medium: return "Medium";
          case Severity::Low: return "Low";
          case Severity::Unknown: break;
      }
      return "Unknown";
  }

  // "2 errors in context 1 of 3:". valgrind -s repeats every error below such a line, which is counted already.
  // --show-error-list=all also lists the suppressed ones: "2 errors (suppressed by NAME) in context 1 of 3:".
  [[nodiscard]] static bool isErrorCount(std::string_view line) {
    const auto count = line.find(" errors "); // one search, because every line is asked
    if (count == std::string_view::npos) return false;
    line.remove_prefix(count);
    return line.starts_with(" errors in context ") || line.starts_with(" errors (suppressed by ");
  }
  [[nodiscard]] bool isRepeated() const { return isErrorCount(errorType); }

  // False for the banner, the summaries and other text of the tool.
  [[nodiscard]] bool isError() const { return getSeverity() != Severity::Unknown; }

  [[nodiscard]] Severity getSeverity() const;

    bool operator==(const LogEntry&) const = default;
};
