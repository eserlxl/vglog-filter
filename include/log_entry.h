#pragma once

#include "canonicalization.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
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
      const auto file = loc.substr(0, end);
      if (file == "???") return {};
      return {file, line};
    }

    static constexpr std::string_view replacements[] = {
        "malloc", "calloc", "realloc", "reallocarray", "free", "posix_memalign",
        "aligned_alloc", "memalign", "valloc", "strlen", "strnlen", "strcpy", "strncpy",
        "strcat", "strncat", "strcmp", "strncmp", "strcasecmp", "strncasecmp", "strchr",
        "strrchr", "strstr", "strdup", "strndup", "memcpy", "memmove", "memset", "memcmp",
        "memchr", "printf", "fprintf", "sprintf", "snprintf", "vprintf", "vfprintf",
        "vsprintf", "vsnprintf", "read", "write", "fread", "fwrite"};

    template <std::size_t N>
    static bool startsWithAny(std::string_view name, const std::string_view (&prefixes)[N]) {
      return std::ranges::any_of(prefixes, [name](std::string_view prefix) { return name.starts_with(prefix); });
    }

    // A frame of Valgrind's replacement functions or of the sanitizer runtime.
    [[nodiscard]] bool isToolInternal() const {
      constexpr std::string_view marks[] = {
          "vg_replace_", "vgpreload_", "/libasan.so", "/liblsan.so", "libclang_rt.",
          "/asan/asan_", "/lsan/lsan_", "/sanitizer_common/sanitizer_",
          "hg_intercepts.c", "drd_pthread_intercepts.c", "_interceptors.cpp.o"};
      if (std::ranges::any_of(marks, [this](std::string_view mark) {
            return location.find(mark) != std::string::npos;
          })) {
        return true;
      }

      // Without a source file: a run time linked into the program, or a C library without debug information.
      if (!location.starts_with("in ")) return false;
      constexpr std::string_view prefixes[] = {
          "operator new", "operator delete", "__asan_", "__lsan_", "__interceptor_",
          "___interceptor_", "__sanitizer_"};
      return std::ranges::contains(replacements, std::string_view{function}) ||
             startsWithAny(function, prefixes);
    }

    // The function itself belongs to the C++ library, not only the type of its result or of an argument.
    [[nodiscard]] bool isStdFunction() const {
      if (!function.contains("std::") && !function.contains("__gnu_cxx::")) return false;
      const std::string text = canonicalization::canon(function); // every template argument list is <T> now
      // The parameters end at the last ")". A "(" before them belongs to the result: (anonymous namespace)::Item&
      auto end = text.rfind(')');
      for (int open = 0; end != text.npos; --end) {
        open += (text[end] == ')') - (text[end] == '(');
        if (open == 0) break;
      }
      std::string_view name = text;
      int depth = 0;
      for (size_t i = 0; i < std::min(end, text.size()); ++i) {
        depth += (text[i] == '(') - (text[i] == ')');
        if (depth != 0 || text[i] != ' ') continue;
        // The name goes on: operator< <T>, and the target type of a conversion operator.
        if (text[i + 1] == '<' || std::string_view(text).substr(0, i).ends_with("::operator")) continue;
        name = std::string_view(text).substr(i + 1);
      }
      // The result can be a pointer or a reference: void (*std::for_each<T>(...))(int&)
      constexpr std::string_view starts[] = {"std::", "__gnu_cxx::", "(*std::", "(&std::"};
      return startsWithAny(name, starts);
    }

    // C keeps these names for its library. Compilers also use them for the start and the end of a program and for
    // the procedures of a Fortran module.
    [[nodiscard]] static bool isReservedName(std::string_view name) {
      constexpr std::string_view compiled[] = {"_Z", "_GLOBAL__", "__static_init", "__cxx_global_", "__tcf_"};
      return name.size() > 1 && name[0] == '_' && (name[1] == '_' || (name[1] >= 'A' && name[1] <= 'Z')) &&
             !startsWithAny(name, compiled) && !name.contains("_MOD_");
    }

    // A program can have a function _compare of its own, so these are only the names that glibc has.
    [[nodiscard]] static bool isGlibcName(std::string_view name) {
      constexpr std::string_view prefixes[] = {
          "_dl_", "_int_free", "_int_malloc", "_int_memalign", "_int_realloc", "_nl_", "_nss_", "_itoa", "_fitoa"};
      return startsWithAny(name, prefixes);
    }

    // Except for the frames of the tool.
    [[nodiscard]] bool isLibraryFrame(std::string_view file, bool bare) const {
      const bool module = location.starts_with("in ");
      // Programs can be installed below /usr/lib and /usr/libexec too.
      const bool installed = location.starts_with("in /usr/lib") || location.starts_with("in /lib");
      if (module && ((installed && location.contains(".so")) || location.contains("/libc.so") ||
                     location.contains("/libc-2.") || location.contains("/ld-musl-") ||
                     location.contains("/libstdc++.so") || location.contains("/libc++"))) return true;
      if (location.contains("/usr/include/") || location.contains("/include/c++/") ||
          location.contains("/libstdc++-v3/") || location.contains("/usr/src/debug/glibc") ||
          location.contains("/build/glibc-") || function.contains("@@GLIBC") ||
          function == "(below main)" || function == "_start" || function.starts_with("_M_") || function.starts_with("_S_"))
        return true;
      if (isStdFunction()) return true;

      // Valgrind can omit the namespace and parameter list on inlined calls.
      static constexpr std::string_view files[] = {
          "basic_string.h", "basic_ios.h", "char_traits.h", "new_allocator.h", "alloc_traits.h",
          "allocated_ptr.h", "ptr_traits.h", "locale_facets.h", "locale_facets_nonio.h",
          "locale_classes.h", "ios_base.h", "ostream.h", "ostream_insert.h", "streambuf_iterator.h",
          "stream_iterator.h", "unique_ptr.h", "shared_ptr.h", "shared_ptr_base.h",
          "shared_ptr_atomic.h", "std_function.h", "std_thread.h", "std_mutex.h", "unique_lock.h",
          "predefined_ops.h", "range_access.h", "ranges_algo.h", "ranges_algobase.h", "ranges_base.h",
          "unordered_map.h", "unordered_set.h", "hashtable_policy.h", "charconv.h", "fs_path.h",
          "stl_algo.h", "stl_algobase.h", "stl_bvector.h", "stl_construct.h", "stl_deque.h",
          "stl_function.h", "stl_heap.h", "stl_iterator.h", "stl_iterator_base_funcs.h",
          "stl_iterator_base_types.h", "stl_list.h", "stl_map.h", "stl_multimap.h", "stl_multiset.h",
          "stl_numeric.h", "stl_pair.h", "stl_queue.h", "stl_set.h", "stl_stack.h", "stl_tempbuf.h",
          "stl_tree.h", "stl_uninitialized.h", "stl_vector.h", "stdio.h", "stdlib.h", "unistd.h",
          "stdio2.h", "stdlib-float.h", "stdlib-bsearch.h", "string_fortified.h", "strings_fortified.h",
          "sysdep-cancel.h", "rounding-mode.h", "allocatestack.c", "clone.S", "regex_internal.c",
          "rtld-malloc.h", "mktime.c", "opendir.c"};
      if (bare && !file.empty() &&
          (!file.contains('.') || file.ends_with(".tcc") || std::ranges::contains(files, file)))
        return true;

      // A program can define its own read in io.c or reader.h, or a C++ function send(Message const&).
      if (!module && !file.ends_with(".c") && !file.ends_with(".S")) return false;
      std::string_view name = function;
      if (name.starts_with("__isoc99_") || name.starts_with("__isoc23_")) name.remove_prefix(9);
      else if (name.starts_with("__")) name.remove_prefix(2);
      static constexpr std::string_view names[] = {
          "_exit", "accept", "asprintf", "atof", "atoi", "atol", "atoll", "bcmp", "bind", "bzero",
          "close", "connect", "dprintf", "exit", "fclose", "fdopen", "fflush", "fgetc", "fgets",
          "fopen", "fputc", "fputs", "freopen", "fscanf", "fstat", "fstatat", "getaddrinfo",
          "getc", "getchar", "getdelim", "getenv", "getline", "ioctl", "localtime", "lstat",
          "memmem", "memrchr", "mktime", "newlocale", "open", "openat", "opendir", "popen",
          "pread", "putchar", "puts", "pwrite", "qsort_r", "readv", "realpath", "recv", "recvfrom",
          "recvmsg", "regcomp", "regexec", "scandir", "scanf", "send", "sendmsg", "sendto",
          "socket", "sscanf", "stat", "stpcpy", "strcasestr", "strcspn", "strftime", "strftime_l",
          "strpbrk", "strspn", "strtod", "strtof", "strtok", "strtok_r", "strtol", "strtoll",
          "strtoul", "strtoull", "tmpfile", "tsearch", "vasprintf", "wcscat", "wcscmp",
          "wcscpy", "wcsdup", "wcslen", "wcsncpy", "writev"};
      if (!std::ranges::contains(replacements, name) && !std::ranges::contains(names, name))
        return false;
      if (module || file.ends_with(".S")) return true;
      file.remove_suffix(2);
      return file == name || (name == "qsort_r" && (file == "qsort" || file == "msort")) ||
             (file.starts_with("io") && file.substr(2) == name) ||
             (file.ends_with("64") && file.substr(0, file.size() - 2) == name);
    }
  };
  std::vector<StackFrame> stackFrames;
  size_t firstStackSize = 0; // Zero means all frames.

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

  // The place of the error: the first frame of the program, behind the tool's own frames and those of the C and
  // C++ library and of system libraries. Without such a frame the first one behind the tool, nullptr without frames.
  [[nodiscard]] const StackFrame* getPrimaryFrame() const {
    if (stackFrames.empty()) return nullptr;
    const StackFrame* primary = nullptr;
    const StackFrame* outside = &stackFrames.front();
    const size_t count = firstStackSize ? firstStackSize : stackFrames.size();

    constexpr std::string_view headers[] = {
        "allocator.h", "hashtable.h", "move.h", "invoke.h", "functional_hash.h", "utility.h"};
    std::unordered_set<std::string_view> libraryFiles;
    std::string_view nextFile;
    bool nextIsLibrary = false;

    // Work back from the callers: what called a function tells more than a name like allocate or __parse.
    for (size_t i = count; i > 0; --i) {
      const auto& frame = stackFrames[i - 1];
      const auto path = frame.fileAndLine().first;
      std::string_view file;
      if (!path.starts_with("in ")) file = path.substr(path.rfind('/') + 1);
      const auto& name = frame.function;
      const auto close = name.rfind(')');
      const bool bare = close == name.npos || name.find('>', close) != name.npos ||
                        name.ends_with("operator()");
      const bool reserved = bare && StackFrame::isReservedName(name);
      const bool internal = reserved || (bare && StackFrame::isGlibcName(name));
      const bool tool = frame.isToolInternal();
      if (!tool) outside = &frame;
      const bool library = tool || frame.isLibraryFrame(file, bare) ||
                           (nextIsLibrary && (internal || (bare && std::ranges::contains(headers, file))));
      // A different source file alone is too weak to implicate other functions in this file.
      if (library && !file.empty()) libraryFiles.insert(path);
      nextIsLibrary = library || libraryFiles.contains(path) || (reserved && nextFile != path);
      nextFile = path;
      if (!nextIsLibrary) primary = &frame;
    }
    return primary ? primary : outside;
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
};


