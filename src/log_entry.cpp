// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "log_entry.h"

#include "canonicalization.h"

#include <algorithm>
#include <charconv>
#include <limits>
#include <ranges>
#include <unordered_set>

namespace {

using Frame = LogEntry::StackFrame;

constexpr std::string_view replacements[] = {
    "malloc", "calloc", "realloc", "reallocarray", "free", "posix_memalign",
    "aligned_alloc", "memalign", "valloc", "strlen", "strnlen", "strcpy", "strncpy",
    "strcat", "strncat", "strcmp", "strncmp", "strcasecmp", "strncasecmp", "strchr",
    "strrchr", "strstr", "strdup", "strndup", "memcpy", "memmove", "memset", "memcmp",
    "memchr", "printf", "fprintf", "sprintf", "snprintf", "vprintf", "vfprintf",
    "vsprintf", "vsnprintf", "read", "write", "fread", "fwrite"};

template <std::size_t N>
bool startsWithAny(std::string_view name, const std::string_view (&prefixes)[N]) {
  return std::ranges::any_of(prefixes, [name](std::string_view prefix) { return name.starts_with(prefix); });
}

// The template argument around a character
std::string_view argumentAt(std::string_view name, size_t found) {
  if (found == name.npos) return {};
  std::vector<size_t> starts; // of the argument at this character and of those around it
  int parentheses = 0;        // "<" and ">" in them can be comparisons, as ">=" is everywhere.
  for (size_t i = 0; (i = canonicalization::skip_operator(name, i)) < name.size(); ++i) {
    parentheses += (name[i] == '(') - (name[i] == ')');
    if ((parentheses > 0 && (name[i] == '<' || name[i] == '>')) || name.substr(i).starts_with(">=")) continue;
    if (std::string_view("<({").contains(name[i])) {
      starts.push_back(i + 1);
    } else if (!starts.empty() && std::string_view(",>)}").contains(name[i])) {
      if (i > found && starts.back() <= found) return name.substr(starts.back(), i - starts.back());
      if (name[i] == ',') starts.back() = i + 1;
      else starts.pop_back();
    }
  }
  return {};
}

// A C++20 constraint stands behind the parameters, "scan<int>(int*) requires  sizeof (T) > 1::<lambda(int)>".
std::string withoutConstraint(std::string_view function) {
  std::string name(function);
  for (size_t at; (at = name.find(" requires ")) != name.npos;) {
    size_t end = std::min(name.find("::<lambda(", at), name.find("::{lambda", at));
    // Without a lambda it goes on to the end of the template argument or of the name.
    if (const auto argument = argumentAt(name, at); end == name.npos && !argument.empty()) end = argument.data() + argument.size() - name.data();
    name.erase(at, end - at);
  }
  return name;
}

// The function itself belongs to the C++ library, not only the type of its result or of an argument.
bool isStdFunction(const std::string& function) {
  // Valgrind leaves a name with a C++20 constraint as it is, "_ZNOSt8expected...", and with "--demangle=no" all of them.
  if (function.starts_with("_Z")) {
    constexpr std::string_view scopes[] = {"St", "Sa", "Sb", "Sd", "Si", "So", "Ss", "9__gnu_cxx", "10__cxxabiv1"};
    const auto scope = function.find_first_not_of("ZNVKROH", 1);
    return scope != function.npos && startsWithAny(std::string_view(function).substr(scope), scopes);
  }
  if (!function.contains("std::") && !function.contains("__gnu_cxx::") && !function.contains("__cxxabiv1::")) return false;
  const std::string text = canonicalization::canon(withoutConstraint(function)); // every template argument list is <T> now
  const auto end = text.rfind(')'); // the end of the parameters
  std::string_view name = text;
  int depth = 0;
  bool inOperator = false; // "operator const std::string&()" and operator"" s(...) go on to their parentheses.
  for (size_t i = 0; i < std::min(end, text.size()); ++i) {
    depth += (text[i] == '(') - (text[i] == ')');
    inOperator = inOperator && depth == 0;
    if (depth != 0 || text[i] != ' ' || inOperator) continue;
    const auto before = std::string_view(text).substr(0, i), after = std::string_view(text).substr(i + 1);
    const auto word = before.substr(before.rfind(':') + 1);
    inOperator = word == "operator" || word == "operator\"\"";
    // The name goes on: operator< <T>, a lambda in f() const or f() &&
    if (inOperator || after.starts_with('<') || after.starts_with("const::") || after.starts_with("const &") || after.starts_with('&')) continue;
    name = after;
  }
  // The result can be a pointer or a reference: void (*std::for_each<T>(...))(int&)
  constexpr std::string_view starts[] = {"std::", "__gnu_cxx::", "__cxxabiv1::", "(*std::", "(&std::"};
  return startsWithAny(name, starts);
}

// Valgrind writes an inlined function without its parameters, "main" has none either.
bool isBare(std::string_view name) {
  if (name.contains(" requires ")) return isBare(withoutConstraint(name));
  const auto close = name.rfind(')');
  return !name.starts_with("_Z") && (close == name.npos || name.find('>', close) != name.npos || name.ends_with("operator()"));
}

// The lambda that a function is made for, "f()::{lambda()#1}" for "Task<int, f()::{lambda()#1}&>::run()"
std::string_view lambdaArgument(std::string_view name) {
  name = argumentAt(name, std::min(name.find("{lambda"), name.find("$_")));
  return name.substr(0, name.find_last_of("}0123456789") + 1); // without "&" and "const"
}

// The last part of a name, "scan<T>" for "void app::scan<int>(int*)" and for the inlined "scan<int>"
std::string lastName(std::string_view function) {
  constexpr std::string_view unnamed = "(anonymous namespace)";
  std::string name = canonicalization::canon(function);
  for (size_t at; (at = name.find(unnamed)) != name.npos;) name.erase(at, unnamed.size());
  // A method of a local class stands behind the parameters of the function around it, so look for the last ones.
  size_t end = std::min(name.find("::{lambda"), name.size());
  int depth = 0;
  for (size_t i = 0, last = end; (i = canonicalization::skip_operator(name, i)) < last; ++i) {
    if (name[i] == '(' && depth++ == 0) end = i;
    depth -= name[i] == ')';
  }
  name.resize(end);
  return name.substr(name.find_last_of(": ") + 1);
}

// "FILE:LINE" or "FILE:LINE:COLUMN"
std::pair<std::string_view, std::string_view> splitLocation(std::string_view location) {
  std::string_view line;
  size_t end = location.size();
  for (int i = 0; i < 2; ++i) {
    const auto prefix = location.substr(0, end);
    const auto colon = prefix.find_last_not_of("0123456789");
    if (colon == std::string_view::npos || prefix[colon] != ':' || colon + 1 == end) {
      break;
    }
    line = prefix.substr(colon + 1);
    end = colon;
  }
  return {location.substr(0, end), line};
}

// What tells an inlined lambda from the others: its name, if what runs it holds that, else the function around it.
std::string describeLambda(const Frame& lambda, std::span<const std::pair<const Frame*, bool>> callers) {
  // They run any object with a call operator.
  constexpr std::string_view runners[] = {"std::thread::_State_impl<", "std::_Function_handler<",
                                          "_ZNSt6thread11_State_impl", "_ZNSt17_Function_handler"};
  const auto lineOf = [](std::string_view location) {
    const auto text = splitLocation(location).second;
    int line = 0;
    std::from_chars(text.data(), text.data() + text.size(), line);
    return line;
  };
  const int wrong = lineOf(lambda.location);
  int start = wrong;
  std::string holder;
  bool nested = false; // The rest of the stack belongs to another lambda that ran this one.
  const Frame* around = nullptr;
  int nearest = std::numeric_limits<int>::max();
  const int elsewhere = nearest - 2; // the distance of a function in another file
  bool behind = false;               // One of the functions so far stands behind the start of the lambda.
  for (const auto& [frame, library] : callers | std::views::reverse) {
    const std::string name = withoutConstraint(frame->function);
    // Several parts of std::sort() run the same lambda. Such function templates begin with the type of their result, and
    // so do "void std::move_only_function<void ()>::_S_invoke<main::{lambda()#1}>(std::_Mofunc_base*)" and two of libc++.
    if (!library || name.starts_with("std::") || name.contains(">::_S_") || name.contains("::__thread_proxy") ||
        name.contains("::__call_impl")) {
      if (const auto argument = lambdaArgument(name); !argument.empty()) return canonicalization::canon(argument);
    }
    // The name of an inlined template holds the function around the lambda, "for_each<int*, sum(int*)::<lambda(int)> >",
    // or after Clang the place where the lambda begins, "for_each<int *, (lambda at a.cc:7:30)>".
    const auto made = name.find("::<lambda("), place = name.find("(lambda at ");
    if (made != name.npos && !nested) {
      const auto argument = argumentAt(name, made);
      const auto function = argument.substr(0, argument.find("::<lambda("));
      // Without parameters it is the class or the namespace of a lambda outside of functions.
      if (!isBare(function) && !function.ends_with("(anonymous namespace)")) holder = canonicalization::canon(function);
    }
    if (place != name.npos) start = lineOf(argumentAt(name, place + 1));
    if (library) {
      if (nearest >= elsewhere && startsWithAny(name, runners)) return frame->function;
      continue;
    }
    if (!holder.empty()) {
      nested = nested || name.starts_with("operator()");
      const bool found = made == name.npos && lastName(name) == lastName(holder); // not what runs the lambda
      if (found && !isBare(name)) holder = canonicalization::canon(frame->function); // It can write the types in another way.
      if (found || !isBare(name)) break;
      continue;
    }
    if (made != name.npos || place != name.npos) continue;
    const bool lambdaAround = name.starts_with("operator()");
    if (lambdaAround && nearest < elsewhere) break; // It called the function that holds this one.
    // A destructor runs the lambda of a scope guard, "_FUN" or "__invoke" one that is used as a function pointer, and
    // gcc -flto can lose the names of inlined functions.
    if (lambdaAround || name.starts_with('~') || name == "_FUN" || name == "__invoke" || name == "UnknownInlinedFun") continue;
    // The function that holds the lambda stands in the same file, and nearer than one that only calls it. After Clang
    // Valgrind often knows only the line, "load (???:12)".
    const auto file = frame->fileAndLine().first;
    const bool sameFile = file.empty() || file == lambda.fileAndLine().first;
    const int line = lineOf(frame->location);
    const int distance = sameFile ? std::max({0, start - line, line - wrong}) : elsewhere + isBare(name);
    // A function behind the lambda runs it, so another one that stands nearer only calls that function. It holds the
    // lambda if it stands right behind it: then the first one is a helper further down.
    if (distance < nearest && (!behind || (!file.empty() && line >= start && distance < 3))) {
      nearest = distance;
      around = frame;
    }
    behind = behind || (sameFile && !file.empty() && line >= start);
    if (!isBare(name)) break;
  }
  return holder.empty() && around ? canonicalization::canon(around->function) : holder;
}

// C keeps these names for its library. Compilers also use them for the start and the end of a program, for the
// procedures of a Fortran module and for a lambda that is passed as a function pointer, "_FUN".
bool isReservedName(std::string_view name) {
  constexpr std::string_view compiled[] = {"_Z", "_GLOBAL__", "__static_init", "__cxx_global_", "__tcf_", "_FUN"};
  return name.size() > 1 && name[0] == '_' && (name[1] == '_' || (name[1] >= 'A' && name[1] <= 'Z')) &&
         !startsWithAny(name, compiled) && !name.contains("_MOD_");
}

// A program can have a function _compare of its own, so these are only the names that glibc has.
bool isGlibcName(std::string_view name) {
  constexpr std::string_view prefixes[] = {
      "_dl_", "_int_free", "_int_malloc", "_int_memalign", "_int_realloc", "_nl_", "_nss_", "_itoa", "_fitoa",
      "_getopt_", "_dlerror_run"};
  return startsWithAny(name, prefixes);
}

// Except for the frames of the tool.
bool isLibraryFrame(const Frame& frame, std::string_view file, bool bare, bool unclear) {
  const auto& [raw, address, function, location] = frame;
  const bool module = location.starts_with("in ");
  constexpr std::string_view starts[] = {"_M_", "_S_", "__gthread_", "_xstat", "_fxstat", "_lxstat",
                                         "execute_native_thread_routine", "~_File_sink"};
  // Programs can be installed below /usr/lib and /usr/libexec too.
  const bool installed = location.starts_with("in /usr/lib") || location.starts_with("in /lib");
  if (module && ((installed && (location.contains(".so") || location.contains(".dylib"))) ||
                 location == "in /usr/lib/dyld" || location.starts_with("in /usr/lib/dyld:") || // or with the processor type
                 location.starts_with("in /System/Library/") || location.contains("/libc.so") ||
                 location.contains("/libc-2.") || location.contains("/ld-musl-") ||
                 location.contains("/libstdc++.so") || location.contains("/libc++") ||
                 (location.contains("libsystem_") && location.contains(".dylib")))) return true; // macOS
  if (location.contains("/usr/include/") || location.contains("include/c++/") ||
      location.contains("/libstdc++-v3/") || location.contains("/usr/src/debug/glibc") ||
      location.contains("/build/glibc-") || function.contains("@@GLIBC") ||
      function == "(below main)" || function == "_start" || startsWithAny(function, starts)) return true;
  // Clang writes the checked functions of glibc as "printf(char const*, ... pass_object_size1)".
  if (function.contains(" pass_object_size") || function.contains(" pass_dynamic_object_size") ||
      isStdFunction(function)) return true;

  // Valgrind can omit the namespace and parameter list on inlined calls.
  static constexpr std::string_view files[] = {
      "basic_string.h", "cow_string.h", "basic_ios.h", "char_traits.h", "new_allocator.h", "alloc_traits.h",
      "allocated_ptr.h", "memory_resource.h", "uses_allocator_args.h", "ptr_traits.h", "locale_facets.h",
      "locale_facets_nonio.h", "locale_classes.h", "locale_conv.h", "ios_base.h", "ostream.h", "ostream_insert.h",
      "streambuf_iterator.h", "stream_iterator.h", "quoted_string.h", "unique_ptr.h", "shared_ptr.h",
      "shared_ptr_base.h", "shared_ptr_atomic.h", "std_function.h", "std_thread.h", "this_thread_sleep.h",
      "std_mutex.h", "unique_lock.h", "exception_ptr.h", "nested_exception.h", "stdexcept_except.h",
      "predefined_ops.h", "range_access.h", "ranges_algo.h", "ranges_algobase.h", "ranges_base.h",
      "ranges_cmp.h", "ranges_uninitialized.h", "ranges_util.h", "mofunc_impl.h", "cpyfunc_impl.h",
      "atomic_base.h", "atomicity.h", "chrono_io.h", "uniform_int_dist.h",
      "unordered_map.h", "unordered_set.h", "hashtable_policy.h", "functional_hash.h", "charconv.h", "fs_path.h", "fs_dir.h",
      "fs_ops.h", "forward_list.h", "node_handle.h", "refwrap.h", "regex_constants.h",
      "stl_algo.h", "stl_algobase.h", "stl_bvector.h", "stl_construct.h", "stl_deque.h",
      "stl_function.h", "stl_heap.h", "stl_iterator.h", "stl_iterator_base_funcs.h",
      "stl_iterator_base_types.h", "stl_list.h", "stl_map.h", "stl_multimap.h", "stl_multiset.h",
      "stl_numeric.h", "stl_pair.h", "stl_queue.h", "stl_set.h", "stl_stack.h", "stl_tempbuf.h",
      "stl_tree.h", "stl_uninitialized.h", "stl_vector.h", "stdio.h", "stdlib.h", "unistd.h",
      "stdio2.h", "stdlib-float.h", "stdlib-bsearch.h", "string_fortified.h", "strings_fortified.h",
      "string3.h", "fcntl2.h", "poll2.h", "socket2.h", "wchar2.h", "mqueue2.h", "inet-fortified.h", "futex-internal.h",
      "sysdep-cancel.h", "rounding-mode.h", "allocatestack.c", "pthread_create.c", "clone.S",
      "clone3.S", "regex_internal.c", "rtld-malloc.h", "mktime.c", "opendir.c", "syscall-template.S", "tempname.c",
      "bindtextdom.c", "ctype.c", "wcfuncs.c", "fnmatch_loop.c", "getopt1.c", "getXXbyYY.c", "getXXbyYY_r.c",
      "getXXent.c", "getXXent_r.c", "_strerror.c", "vfprintf-internal.c", "alloc_buffer.h", "resolv_conf.c",
      "resolv_context.c"};
  // Functions of the C++ library in print.h, chrono.h and regex.h. A project can have files with these names as well,
  // with functions such as count_ms().
  static constexpr std::string_view print[] = {"vprint_nonunicode", "vprint_unicode"}; // also with "_buffered"
  static constexpr std::string_view chrono[] = {
      "abs<", "ceil<", "count", "duration<", "duration_cast<", "floor<", "operator", "round<", "time_point_cast<",
      "time_since_epoch", "to_time_t"};
  static constexpr std::string_view regex[] = {
      "basic_regex", "~basic_regex", "regex_iterator", "regex_match<", "regex_replace<", "regex_search<", "regex_token_iterator"};
  const auto isOneOf = [&function](const auto& names) {
    return std::ranges::any_of(names, [&function](std::string_view name) {
      return function.starts_with(name) && (name.ends_with('<') || function.size() == name.size() ||
                                            std::string_view("<=>!+-*/%").contains(function[name.size()]));
    });
  };
  // "main (<stdin>:3)" is code from a pipe, "yylex (<stdout>:850)" a lexer that make has built with "lex -t".
  if (bare && !file.empty() &&
      ((!file.contains('.') && !file.starts_with('<')) || file.ends_with(".tcc") || file.ends_with("intrin.h") || std::ranges::contains(files, file) ||
       (location.starts_with("move.h:") && function.starts_with("swap<")) ||
       // std::bind_front(): "_Binder", "~_Binder", "_S_call<int>", "operator()<int>"
       (location.starts_with("binders.h:") &&
        (function.starts_with("operator()<") || isReservedName(std::string_view(function).substr(function.starts_with('~'))))) ||
       (location.starts_with("print.h:") && startsWithAny(function, print)) ||
       (location.starts_with("chrono.h:") && isOneOf(chrono)) ||
       (location.starts_with("regex.h:") && isOneOf(regex))))
    return true;

  // A program can define its own read in io.c or reader.h, or a C++ function send(Message const&).
  const bool header = (file == "stat.h" && function.contains("stat")) || (file == "syslog.h" && function.ends_with("syslog")) ||
                      (file == "ctype.h" && function.starts_with("to"));
  if (!module && !file.ends_with(".c") && !file.ends_with(".S") && !header) return false;
  std::string_view name = function;
  if (name.starts_with("__isoc99_") || name.starts_with("__isoc23_")) name.remove_prefix(9);
  else if (name.starts_with("__")) name.remove_prefix(2);
  // POSIX keeps the first names, and only glibc has "fwrite_unlocked (iofwrite_u.c)".
  if (name.starts_with("pthread_") || (name.ends_with("_unlocked") && file.ends_with("_u.c"))) return true;
  if (unclear && name == function) return false;
  // "fopen64 (iofopen.c)", "localtime_r (localtime.c)", "strerror_l (strerror_l.c)", "stat (stat64.c)"
  const auto shorten = [](std::string_view& text) {
    if (text.ends_with("64") || text.ends_with("_l") || text.ends_with("_r")) text.remove_suffix(2);
  };
  shorten(name);
  if (!module && file.ends_with(".c")) {
    file.remove_suffix(2);
    shorten(file);
    if (file != name && (!file.starts_with("io") || file.substr(2) != name) && (name != "qsort" || file != "msort"))
      return false;
  }
  // Functions of glibc that many programs use, in a file of the same name. A program can well have an
  // error(), err() or warn() of its own in such a file.
  static constexpr std::string_view names[] = {
      "_exit", "abort", "accept", "accept4", "access", "alarm", "asprintf", "atof", "atoi", "atol", "atoll", "backtrace",
      "bcmp", "bind", "bzero", "chdir", "chmod", "chown", "chroot", "clearerr", "clock_gettime", "close",
      "closedir", "connect", "ctime", "dcgettext", "dcngettext", "dirfd", "dirname", "dladdr", "dlclose",
      "dlerror", "dlopen", "dlsym", "dprintf", "dup", "dup2", "epoll_create1", "epoll_ctl", "epoll_pwait",
      "epoll_pwait2", "epoll_wait", "eventfd", "eventfd_read", "execl", "execv", "execve", "execvp", "execvpe", "exit",
      "explicit_bzero", "faccessat", "fchmod", "fchown", "fclose", "fcntl", "fdatasync", "fdopen", "fdopendir",
      "feof", "ferror", "fflush", "fgetc", "fgets", "fgetws", "fileno", "flock", "flockfile", "fnmatch", "fopen", "fputc",
      "fputs", "freopen", "fscanf", "fseek", "fseeko", "fstat", "fstatat", "fstatfs", "fsync", "ftell", "ftello",
      "ftruncate", "funlockfile", "gai_strerror", "getaddrinfo", "getc", "getchar", "getcwd", "getdelim",
      "getenv", "gethostname", "getline", "getnameinfo", "getopt", "getpeername", "getrandom", "getrlimit",
      "getrusage", "getsockname", "getsockopt", "gettimeofday", "getwc", "getwchar", "gmtime", "iconv", "iconv_close", "iconv_open",
      "inet_ntop", "inet_pton", "ioctl", "isatty", "kill", "link", "listen", "localtime", "longjmp", "lseek",
      "lstat", "madvise", "mbrtoc32", "mbrtowc", "mbsinit", "mbstowcs", "memmem", "mempcpy", "memrchr",
      "memset_explicit", "mkdir", "mkostemp", "mkstemp", "mktime", "mmap", "mprotect", "munmap", "nanosleep",
      "newlocale", "nl_langinfo", "open", "openat", "opendir", "pause", "pclose", "perror", "pipe", "pipe2", "poll",
      "popen", "posix_fadvise", "ppoll", "prctl", "pread", "pselect", "putc", "putchar", "putenv", "puts", "pwrite", "qsort", "raise",
      "readdir", "readlink", "readv", "realpath", "recv", "recvfrom", "recvmmsg", "recvmsg", "regcomp", "regexec", "remove",
      "rename", "rewind", "rmdir", "scandir", "scanf", "sched_getaffinity", "select", "send", "sendmmsg", "sendmsg", "sendto",
      "setbuf", "setenv", "setgid", "setgroups", "setlocale", "setrlimit", "setsockopt", "setuid", "setvbuf",
      "shm_open", "shutdown", "sigaction", "sigaddset", "sigfillset", "signal", "signalfd", "sigprocmask", "sigsuspend", "sigtimedwait", "sigwait",
      "sleep", "socket", "socketpair", "sscanf", "stat", "statfs", "statx", "stpcpy", "strcasestr", "strchrnul",
      "strcspn", "strerror", "strftime", "strlcpy", "strpbrk", "strsep", "strsignal", "strspn", "strtod",
      "strtof", "strtok", "strtol", "strtoll", "strtoul", "strtoull", "symlink", "syscall", "sysconf", "syslog",
      "system", "tcgetattr", "tcsetattr", "textdomain", "thrd_sleep", "time", "timegm", "timerfd_create", "timerfd_settime",
      "tmpfile", "tolower", "toupper", "tsearch", "tzset", "umask", "uname", "ungetc", "unlink", "unlinkat",
      "uselocale", "usleep", "utime", "utimensat", "vasprintf", "wait", "wait4", "waitid", "waitpid", "wcscat", "wcscmp",
      "wcscpy", "wcsdup", "wcslen", "wcsncpy", "wcwidth", "wmemcpy", "writev"};
  return std::ranges::contains(replacements, name) || std::ranges::contains(names, name);
}

} // namespace

std::pair<std::string_view, std::string_view> Frame::fileAndLine() const {
  const auto [file, line] = splitLocation(location);
  if (file == "???") return {};
  return {file, line};
}

bool Frame::isToolInternal() const {
  constexpr std::string_view marks[] = {
      "vg_replace_", "vgpreload_", "/libasan.so", "/liblsan.so", "clang_rt.",
      "/asan/asan_", "/lsan/lsan_", "/sanitizer_common/sanitizer_",
      R"(\asan\asan_)", R"(\sanitizer_common\sanitizer_)",
      "hg_intercepts.c", "drd_pthread_intercepts.c", "_interceptors.cpp.o"};
  constexpr std::string_view own[] = {"VALGRIND_PRINTF", "vgPlain_", "__sanitizer::", "__asan::", "__lsan::"};
  if (startsWithAny(function, own) || std::ranges::any_of(marks, [this](std::string_view mark) {
        return location.find(mark) != std::string::npos;
      })) {
    return true;
  }

  // Without a source file: a run time linked into the program, or a C library without debug information.
  if (!location.empty() && !location.starts_with("in ")) return false;
  constexpr std::string_view prefixes[] = {
      "operator new", "operator delete", "__asan_", "__lsan_", "__interceptor_",
      "___interceptor_", "__sanitizer_", "MemcmpInterceptorCommon(", "printf_common("};
  return std::ranges::contains(replacements, std::string_view{function}) ||
         startsWithAny(function, prefixes);
}

const Frame* LogEntry::getPrimaryFrame(std::string* lambda) const {
  if (primaryIndex) return &stackFrames[*primaryIndex];
  if (stackFrames.empty()) return nullptr;
  const StackFrame* primary = nullptr;
  const StackFrame* outside = &stackFrames.front();

  // Headers of the C++ library whose names a project can use as well, each with the files that call its functions.
  // isLibraryFrame() knows those of move.h, print.h and binders.h, which call functions of the program.
  using File = std::pair<std::string_view, std::string_view>;
  constexpr File headers[] = {
      {"allocator.h", "alloc_traits.h"}, {"allocator.h", "allocator.h"}, {"hashtable.h", "unordered_map.h"},
      {"hashtable.h", "unordered_set.h"}, {"hashtable.h", "hashtable_policy.h"}, {"hashtable.h", "hashtable.h"},
      {"fast_float.h", "floating_from_chars.cc"}, {"fast_float.h", "fast_float.h"}, {"move.h", "-"}, {"print.h", "-"},
      {"binders.h", "-"}};
  constexpr std::string_view allocator[] = {"allocate", "allocate_at_least", "deallocate"};
  std::vector<std::pair<const StackFrame*, bool>> frames; // the last caller first, and whether the library has it
  size_t callers = 0; // of the place
  std::unordered_set<std::string_view> libraryFiles;
  std::string_view nextFile;
  bool nextIsLibrary = false;

  // Work back from the callers: what called a function tells more than a name like allocate or __parse.
  for (const auto& frame : firstStack() | std::views::reverse) {
    const auto [path, line] = frame.fileAndLine();
    std::string_view file;
    if (!path.starts_with("in ")) file = path.substr(path.find_last_of("/\\") + 1);
    const auto& name = frame.function;
    const bool bare = isBare(name);
    const bool reserved = bare && isReservedName(name);
    const bool internal = bare && (reserved || isGlibcName(name));
    const bool tool = frame.isToolInternal();
    if (!tool) outside = &frame;
    // Code that is not loaded any more, or a jump to nowhere.
    const bool unknown = name == "???" && path.empty();
    // Clang links the functions that it replaces into the program. They have no source file, their caller has. In a
    // report of GCC, which never writes a column behind the line, such a function belongs to the program.
    const bool sanitizer = frame.raw.starts_with("    #");
    const bool linkedIn = sanitizer && path.starts_with("in ") && !path.contains(".so") && primary &&
                          std::ranges::count(primary->location.substr(primary->location.find_last_of("/\\") + 1), ':') > 1;
    // Without -g a function connect() of the program looks like that of a static glibc. Only its caller can tell.
    const bool unclear = !sanitizer && path.starts_with("in ") && !(nextIsLibrary && nextFile == path) &&
                         (!primary || primary->location.starts_with("in "));
    // GCC compiles the lambda of std::call_once() into a function of the library, "std::once_flag::...::_FUN() (a.cpp:18)"
    // or "std::call_once<...>::{lambda()#1}::operator()() const (a.cpp:18)".
    const bool lambdaOfOnce = (name.ends_with("::_FUN()") || name.starts_with("std::call_once<")) && primary &&
                              !file.empty() && path == primary->fileAndLine().first;
    // The library's hashtable.h calls operator() of the program for the hash of a key, but it has none itself.
    const bool library = tool || unknown || linkedIn || (isLibraryFrame(frame, file, bare, unclear) && !lambdaOfOnce) ||
                         (nextIsLibrary && (internal || (bare && !name.starts_with("operator()") &&
                                                         (path != "allocator.h" || std::ranges::contains(allocator, name)) &&
                                                         std::ranges::contains(headers, File{path, nextFile}))));
    // A different source file alone is too weak to implicate other functions in this file. Without -g Clang names
    // the file of the program also for the parts of the library that were compiled into it, but no line.
    if (library && !line.empty() && !std::ranges::contains(headers, path, &File::first)) libraryFiles.insert(path);
    nextIsLibrary = library || (bare && libraryFiles.contains(path)) || (reserved && nextFile != path);
    nextFile = path;
    if (!nextIsLibrary) {
      primary = &frame;
      callers = frames.size();
    }
    if (lambda) frames.emplace_back(&frame, nextIsLibrary);
  }
  if (lambda) {
    // An optimized build can leave nothing of the lambda but "std::thread::_State_impl<...>::_M_run() (std_thread.h:255)".
    if (!primary) *lambda = canonicalization::canon(lambdaArgument(outside->function));
    else if (primary->function.starts_with("operator()")) *lambda = describeLambda(*primary, std::span(frames).first(callers));
  }
  return primary ? primary : outside;
}

std::string LogEntry::details() const {
  if (stackFrames.empty() || notesOutsideStack) return rawContent;
  std::string text;
  for (const auto& line : stackTrace) {
    if (!text.empty()) text += '\n';
    text += line;
  }
  return text;
}

std::vector<std::string> LogEntry::markedContext() const {
  auto lines = sourceContext;
  for (size_t i = 0; i < lines.size(); ++i) lines[i].insert(0, i == errorLine ? "> " : "  ");
  return lines;
}

LogEntry::Severity LogEntry::getSeverity() const {
    if (isRepeated())
        return Severity::Unknown;
    if (errorType.starts_with("Thread #") && errorType.ends_with(" was created")) // Helgrind explains the next error
        return Severity::Unknown;
    for (auto high : {"Invalid read", "Invalid write", "Invalid free", "Mismatched ",
                      "Jump to the invalid address", "Source and destination overlap",
                      "ninitialised value(s)", "Use of uninitialised", "ninitialised byte",
                      "unaddressable", "Process terminating"})
        if (matchesErrorType(high)) return Severity::High;
    if (rawContent.find("ERROR: AddressSanitizer:") != std::string::npos)
        return Severity::High;
    if (isLeak())
        return Severity::Medium;
    if (matchesErrorType("still reachable"))
        return Severity::Low;
    if (stackFrames.empty())
        return Severity::Unknown;
    // Two stacks that are no error: of Valgrind itself, which has failed, and of a message that the program prints
    const std::string_view place = stackFrames.front().location; // "in /usr/lib/valgrind/memcheck-amd64-linux"
    constexpr std::string_view systems[] = {"-linux", "-freebsd", "-darwin", "-solaris"};
    if (place.starts_with("m_libcassert.c:") || errorType.contains("VALGRIND_PRINTF_") ||
        (place.contains("/valgrind/") &&
         std::ranges::any_of(systems, [place](auto system) { return place.ends_with(system); })))
        return Severity::Unknown;
    return Severity::High;
}
