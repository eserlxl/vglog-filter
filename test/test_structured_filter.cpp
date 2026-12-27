#include "test_helpers.h"

int main() {
  const struct {
    const char* name;
    void (*configure)(FilterConfig&);
    const char* log;
    const char* expected;
  } cases[] = {
      {"Type filtering",
       [](FilterConfig& f) { f.excludeTypes = {"Process terminating"}; },
       "==123== Invalid read of size 4\n==123==    at 0x400: main (test.c:10)\n"
       "==123== Process terminating with default action of signal 11\n"
       "==123==    at 0x400: raise (raise.c:1)\n",
       "1: Invalid read of size 4\n  main @ test.c:10\n"},
      {"Stack Regex filtering",
       [](FilterConfig& f) { f.excludeStackPatterns = {".*libcursed.*"}; },
       "==123== Invalid read\n==123==    at 0x400: main (test.c:10)\n"
       "==123== Invalid write\n==123==    at 0x500: evil_func (libcursed.so:99)\n",
       "1: Invalid read\n  main @ test.c:10\n"},
      {"Thread filtering",
       [](FilterConfig& f) { f.excludeThreads = {2}; },
       "==123== Thread 1: Invalid read\n==123==    at 0x400: main (test.c:10)\n"
       "==123== Thread 2: Invalid write\n==123==    at 0x500: bad (test.c:20)\n",
       "1: Invalid read\n  main @ test.c:10\n"},
      {"Source Path filtering",
       [](FilterConfig& f) { f.excludeSourcePaths = {"vendor/lib3rd"}; },
       "==123== Invalid read\n==123==    at 0x400: main (test.c:10)\n"
       "==123== Invalid write\n==123==    at 0x500: bad (vendor/lib3rd/bad.c:20)\n",
       "1: Invalid read\n  main @ test.c:10\n"},
  };

  if (!Options{}.trim) {
    std::cerr << "FAIL: Trimming should be enabled by default\n";
    return 1;
  }

  bool passed = true;
  for (const auto& test : cases) {
    Options opt;
    opt.markers = {std::string(DEFAULT_MARKER)}; // in none of the logs, so all lines count
    test.configure(opt.filter);
    const bool ok = expect_text(test.name, outline(process_log(test.log, opt)), test.expected);
    if (ok) TEST_PASS(test.name);
    passed &= ok;
  }
  return passed ? 0 : 1;
}
