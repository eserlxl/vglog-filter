#include "log_processor.h"
#include "parsers/valgrind_parser.h"
#include "parsers/asan_parser.h"
#include "store_log_writer.h"
#include "test_helpers.h"
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace parsers;

bool test_valgrind_parser() {
  ValgrindParser parser;
  
  // Test Block Start
  std::vector<std::string> valid_starts = {
      "==123== Invalid read of size 4",
      "==123== Conditional jump or move depends on uninitialised value(s)",
      "==123== bytes in 1 blocks are definitely lost"
  };
  
  for (const auto& line : valid_starts) {
    TEST_ASSERT(parser.isBlockStart(line), "Should be block start: " + line);
    TEST_ASSERT(parser.isRelevant(line), "Should be relevant: " + line);
  }
  
  std::string not_start = "==123==    at 0x4C29F73: malloc (vg_replace_malloc.c:299)";
  TEST_ASSERT(!parser.isBlockStart(not_start), "Stack frame is not block start");
  TEST_ASSERT(parser.isRelevant(not_start), "Stack frame IS relevant");
  
  TEST_ASSERT(!parser.isRelevant("Just some noise"), "Noise is not relevant");
  
  // Test PID Extraction
  auto pid = parser.extractPid("==12345== Error");
  TEST_ASSERT(pid.has_value() && *pid == 12345, "Should extract PID 12345");
  
  TEST_PASS("ValgrindParser");
  return true;
}

bool test_asan_parser() {
  AsanParser parser;
  
  // Test Block Start
  std::string start1 = "=================================================================";
  TEST_ASSERT(parser.isBlockStart(start1), "Separator block start");
  TEST_ASSERT(!parser.isRelevant(start1), "Separator is discarded");
  
  std::string start2 = "==12345==ERROR: AddressSanitizer: heap-use-after-free on address 0x60b000000040";
  TEST_ASSERT(parser.isBlockStart(start2), "Explicit ASAN Error start");
  TEST_ASSERT(parser.isRelevant(start2), "ASan headline is relevant");
  
  std::string stack = "    #0 0x7f1a2b3c4d in free /usr/include/stdlib.h:10";
  TEST_ASSERT(!parser.isBlockStart(stack), "Stack frame not start");
  TEST_ASSERT(parser.isRelevant(stack), "Stack frame is relevant");
  
  // Test Parsing
  std::string block = 
      "==1==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x...\n"
      "READ of size 4 at 0x...\n"
      "    #0 0x123 in main /src/main.cpp:25:8\n"
      "    #1 0x456 in _start /lib/libc:debug.so\n";
      
  auto entry = parser.parseBlock(block);
  TEST_ASSERT(entry.pid == 1, "Parsed PID 1");
  TEST_ASSERT(entry.errorType == "heap-buffer-overflow", "Parsed Type");
  TEST_ASSERT(entry.stackFrames.size() == 2, "Parsed 2 frames");
  TEST_ASSERT(entry.stackFrames[0].function == "main", "Parsed function main");
  TEST_ASSERT(entry.stackFrames[0].raw == "    #0 0x123 in main /src/main.cpp:25:8",
              "Preserved raw frame");
  const auto [file, line] = entry.stackFrames[0].fileAndLine();
  TEST_ASSERT(file == "/src/main.cpp" && line == "25", "Split file, line and column");
  const auto [library, libraryLine] = entry.stackFrames[1].fileAndLine();
  TEST_ASSERT(library == "/lib/libc:debug.so" && libraryLine.empty(), "Preserved file without line");
  TEST_ASSERT(parser.scrubLine("0xADDR 0x123") == "0xADDR 0xADDR", "Scrubbing preserves placeholders");

  const auto unknown = parser.parseBlock("==1==ERROR: AddressSanitizer: error\n    #0 0x1  (<unknown module>)\n");
  TEST_ASSERT(unknown.stackFrames.size() == 1 && unknown.stackFrames[0].location == "(<unknown module>)", "Unknown module location");

  for (const char* location : {"in /usr/lib/liblsan.so.0",
                               "in /usr/lib/clang/lib/linux/libclang_rt.asan-x86_64.so",
                               "../libsanitizer/asan/asan_malloc_linux.cpp:69",
                               "compiler-rt/lib/lsan/lsan_interceptors.cpp:56:3",
                               "../libsanitizer/sanitizer_common/sanitizer_common_interceptors.inc:827"}) {
    LogEntry::StackFrame frame;
    frame.location = location;
    TEST_ASSERT(frame.isToolInternal(), location);
  }

  // Shortened real double-free report with BuildIds, nameless runtime frame, and secondary stacks.
  const std::string doubleFreeRaw =
      "=================================================================\n"
      "==7==ERROR: AddressSanitizer: attempting double-free on 0x602000000010 in thread T0:\n"
      "    #0 0x7fbf2a12ae91  (/usr/lib/libasan.so.8+0x12ae91) (BuildId: b8a42410)\n"
      "    #1 0x7fbf2a12e421 in operator delete(void*, unsigned long) (/usr/lib/libasan.so.8+0x12e421) (BuildId: b8a42410)\n"
      "    #2 0x55efa68632b3 in f(int, char*) src/app.c:7\n"
      "    #3 0x7fbf298278b8 in __libc_start_main (/usr/lib/libc.so.6+0x278b8) (BuildId: 122fad69)\n"
      "\nfreed by thread T0 here:\n"
      "    #0 0x7fbf2a12ae91 in free (/usr/lib/libasan.so.8+0x12ae91) (BuildId: b8a42410)\n"
      "    #1 0x55efa6863290 in first_free src/app.c:4\n"
      "\npreviously allocated by thread T0 here:\n"
      "    #0 0x7fbf2a12b100 in malloc (/usr/lib/libasan.so.8+0x12b100)\n"
      "    #1 0x55efa6863270 in make_buf src/app.c:2\n"
      "SUMMARY: AddressSanitizer: double-free src/app.c:7 in f(int, char*)\n";

  std::string scrubbed;
  std::istringstream lines(doubleFreeRaw);
  for (std::string rawLine; std::getline(lines, rawLine);) scrubbed += parser.cleanRaw(rawLine) + '\n';
  for (const auto& raw : {doubleFreeRaw, scrubbed}) {
    const auto df = parser.parseBlock(raw);
    TEST_ASSERT(df.stackFrames.at(4).address == (raw == scrubbed ? "0xADDR" : "0x7fbf2a12ae91"), "Double-free address");
    TEST_ASSERT(df.pid == 7, "Double-free PID");
    TEST_ASSERT(df.errorType == "double-free", "Double-free type from SUMMARY");
    TEST_ASSERT(df.stackFrames.size() == 8 && df.stackTrace.size() == 8, "Kept all frames including nameless");
    for (size_t i = 0; i < df.stackFrames.size(); ++i) {
      TEST_ASSERT(df.stackFrames[i].raw == df.stackTrace[i], "Frame raw equals stackTrace entry");
    }
    TEST_ASSERT(df.stackFrames[0].function.empty() &&
                    df.stackFrames[0].location == "in /usr/lib/libasan.so.8" &&
                    df.stackFrames[0].isToolInternal(),
                "Nameless libasan frame parsed");
    TEST_ASSERT(df.stackFrames[1].function == "operator delete(void*, unsigned long)" &&
                    df.stackFrames[1].location == "in /usr/lib/libasan.so.8" &&
                    df.stackFrames[1].isToolInternal(),
                "Function with spaces and parens parsed");
    TEST_ASSERT(df.stackFrames[2].function == "f(int, char*)" &&
                    df.stackFrames[2].location == "src/app.c:7" &&
                    !df.stackFrames[2].isToolInternal(),
                "User frame parsed");
    TEST_ASSERT(df.stackFrames[3].function == "__libc_start_main" &&
                    df.stackFrames[3].location == "in /usr/lib/libc.so.6" &&
                    !df.stackFrames[3].isToolInternal(),
                "Module frame without source line drops BuildId");
    TEST_ASSERT(df.stackFrames[6].function == "malloc" &&
                    df.stackFrames[6].location == "in /usr/lib/libasan.so.8",
                "Module frame without BuildId parsed");
    const auto* primary = df.getPrimaryFrame();
    TEST_ASSERT(primary != nullptr && primary == &df.stackFrames[2],
                "Primary frame skips leading runtime frames and stays in first stack");
  }

  Options options;
  auto writer = std::make_unique<StoreLogWriter>();
  const auto& entries = writer->getEntries();
  LogProcessor processor(options, std::move(writer));
  std::istringstream doubleFreeInput(doubleFreeRaw);
  processor.processStream(doubleFreeInput);
  TEST_ASSERT(entries.size() == 1 && entries.front().stackFrames.size() == 8 &&
                  entries.front().rawContent.ends_with("SUMMARY: AddressSanitizer: double-free src/app.c:7 in f(int, char*)\n"),
              "Double-free stays together across blank lines through its summary");

  // Shortened real bad-free report (with and without SUMMARY line).
  const std::string badFreeHead =
      "==7==ERROR: AddressSanitizer: attempting free on address which was not malloc()-ed: 0x7b61b2be0011 in thread T0\n"
      "    #0 0x7fbf2a12c0c1 in free (/usr/lib/libclang_rt.asan-x86_64.so+0x12c0c1)\n"
      "    #1 0x55efa68632b3 in release src/app.c:15:3\n";
  const auto badFreeFull = parser.parseBlock(
      badFreeHead + "SUMMARY: AddressSanitizer: bad-free src/app.c:15 in release\n");
  TEST_ASSERT(badFreeFull.errorType == "bad-free", "Bad-free type from SUMMARY");
  TEST_ASSERT(badFreeFull.stackFrames.size() == 2 && badFreeFull.stackFrames[0].isToolInternal(),
              "libclang_rt recognized as internal");
  TEST_ASSERT(badFreeFull.getPrimaryFrame() == &badFreeFull.stackFrames[1],
              "Bad-free primary frame is user frame");

  const auto badFreeTruncated = parser.parseBlock(badFreeHead);
  TEST_ASSERT(badFreeTruncated.errorType == "free", "Truncated bad-free skips leading attempting");

  const auto doubleFreeTruncated = parser.parseBlock(
      "==7==ERROR: AddressSanitizer: attempting double-free on 0x602000000010 in thread T0:\n");
  TEST_ASSERT(doubleFreeTruncated.errorType == "double-free" &&
                  doubleFreeTruncated.stackFrames.empty() &&
                  doubleFreeTruncated.getPrimaryFrame() == nullptr,
              "Truncated double-free without frames");

  // Shortened real heap-buffer-overflow report with clang column and runtime source paths.
  const std::string hbo =
      "==7==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x602000000014 at pc 0x5501 bp 0x7ff0 sp 0x7fe8\n"
      "READ of size 4 at 0x602000000014 thread T0\n"
      "    #0 0x5501 in read_oob src/app.c:21:12\n"
      "    #1 0x7fbf298278b8 in __libc_start_main (/usr/lib/libc.so.6+0x278b8) (BuildId: 122fad69)\n"
      "previously allocated by thread T0 here:\n"
      "    #0 0x7fbf2a12b100 in malloc compiler-rt/lib/asan/asan_malloc_linux.cpp:68:3\n"
      "    #1 0x5500 in main src/app.c:19:5\n"
      "SUMMARY: AddressSanitizer: heap-buffer-overflow src/app.c:21:12 in read_oob\n";
  const auto hboEntry = parser.parseBlock(hbo);
  TEST_ASSERT(hboEntry.errorType == "heap-buffer-overflow", "HBO type");
  TEST_ASSERT(hboEntry.stackFrames.size() == 4, "HBO parsed all frames");
  TEST_ASSERT(hboEntry.stackFrames[2].isToolInternal(), "/asan/asan_ recognized as internal");
  const auto [hboFile, hboLine] = hboEntry.getPrimaryFrame()->fileAndLine();
  TEST_ASSERT(hboFile == "src/app.c" && hboLine == "21", "HBO primary frame file and line");

  // SEGV, alloc-dealloc-mismatch, and numeric leak SUMMARY line.
  const auto segv = parser.parseBlock(
      "==7==ERROR: AddressSanitizer: SEGV on unknown address 0x000000000000 (pc 0x56366dfcc392 bp 0x7ffe851d0220 sp 0x7ffe851d0190 T0)\n"
      "    #0 0x56366dfcc392 in crash src/app.c:30\n");
  TEST_ASSERT(segv.errorType == "SEGV", "SEGV headline type");

  const auto mismatch = parser.parseBlock(
      "==7==ERROR: AddressSanitizer: alloc-dealloc-mismatch (malloc vs operator delete) on 0x7b93573e0010\n"
      "    #0 0x7fbf2a12e421 in operator delete(void*, unsigned long) (/usr/lib/libasan.so.8+0x12e421)\n"
      "    #1 0x5502 in cleanup src/app.c:35\n"
      "SUMMARY: AddressSanitizer: alloc-dealloc-mismatch (/usr/lib/libasan.so.8+0x12e421) in operator delete(void*, unsigned long)\n");
  TEST_ASSERT(mismatch.errorType == "alloc-dealloc-mismatch", "Mismatch type");
  TEST_ASSERT(mismatch.getPrimaryFrame() == &mismatch.stackFrames[1], "Mismatch primary frame");

  // A SUMMARY line starting with a number (as in leak reports) must not replace the error type.
  const auto numericSummary = parser.parseBlock(
      "==7==ERROR: AddressSanitizer: memory-leak on address 0x602000000010\n"
      "    #0 0x7fbf2a12b100 in malloc (/usr/lib/liblsan.so.0+0x12b100)\n"
      "    #1 0x7fbf2a12b101 in lsan_alloc compiler-rt/lib/lsan/lsan_interceptors.cpp:72\n"
      "    #2 0x5503 in leak src/app.c:40\n"
      "SUMMARY: AddressSanitizer: 8 byte(s) leaked in 1 allocation(s).\n");
  TEST_ASSERT(numericSummary.errorType == "memory-leak", "Numeric SUMMARY ignored");
  TEST_ASSERT(numericSummary.stackFrames[0].isToolInternal() &&
                  numericSummary.stackFrames[1].isToolInternal() &&
                  !numericSummary.stackFrames[2].isToolInternal(),
              "liblsan and /lsan/lsan_ recognized as internal");
  TEST_ASSERT(numericSummary.getPrimaryFrame() == &numericSummary.stackFrames[2],
              "Primary frame skips multiple LSan runtime frames");
  
  TEST_PASS("AsanParser");
  return true;
}

bool test_auto_parser() {
  Options options;
  options.jobs = 2;
  auto writer = std::make_unique<StoreLogWriter>();
  const auto& entries = writer->getEntries();
  LogProcessor processor(options, std::move(writer));
  const std::string sep = "=================================================================\n";
  std::istringstream mixed(
      "==1== Invalid read of size 4\n" + sep + "==1==    at 0x1: read (a.c:1)\n" + sep +
      "==2==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x123\n    #0 0x123 in f a.c:5:10\n"
      "==3== Invalid write of size 4\n==3==    at 0x1: write (a.c:2)\n" + sep +
      "==4==ERROR: AddressSanitizer: heap-use-after-free on address 0x456\n    #0 0x456 in g a.c:9:3\n" + sep);
  processor.processStream(mixed);

  TEST_ASSERT(entries.size() == 4, "One entry per report in mixed input");
  TEST_ASSERT(entries[0].pid == 1 && entries[0].errorType == "Invalid read of size 4" &&
                  entries[0].stackFrames.size() == 1,
              "Valgrind entry before ASan, not cut by a line of the program");
  TEST_ASSERT(entries[1].pid == 2 && entries[1].errorType == "heap-buffer-overflow",
              "ASan entry after Valgrind");
  TEST_ASSERT(entries[2].pid == 3 && entries[2].errorType == "Invalid write of size 4",
              "Valgrind entry after ASan");
  TEST_ASSERT(entries[3].pid == 4 && entries[3].errorType == "heap-use-after-free",
              "ASan entry before trailing separator");
  TEST_ASSERT(entries[1].signature == "heap-buffer-overflow\n    #0 0xADDR in f a.c:5:10\n",
              "Canonical ASan signature");

  std::istringstream second("==5== Error\n==5==    at 0x1: f (a.c:3)\n");
  processor.processStream(second);
  TEST_ASSERT(entries.size() == 5 && entries[4].pid == 5 && entries[4].errorType == "Error",
              "Each input starts with Valgrind");
  TEST_PASS("Auto parser");
  return true;
}

bool test_lsan_report() {
  const std::string direct =
      "Direct leak of 40 byte(s) in 1 object(s) allocated from:\n"
      "    #0 0x7f59be32c0c1 in malloc (/usr/lib/libasan.so.8+0x12c0c1) (BuildId: b8a42410)\n"
      "    #1 0x55cd9c1c0196 in one() src/two.cpp:3\n";
  const std::string indirect =
      "Indirect leak of 8 byte(s) in 1 object(s) allocated from:\n"
      "    #0 0x7f59be32c0c1 in malloc (/usr/lib/libasan.so.8+0x12c0c1) (BuildId: b8a42410)\n"
      "    #1 0x55cd9c1c01cb in two() src/two.cpp:4\n";
  const std::string report =
      "=================================================================\n"
      "==9==ERROR: LeakSanitizer: detected memory leaks\n\n" + direct + '\n' + indirect;

  for (const auto mode : {SanitizerType::Auto, SanitizerType::Asan}) {
    for (const std::string end : {"\nSUMMARY: AddressSanitizer", "SUMMARY: AddressSanitizer", "SUMMARY: LeakSanitizer"}) {
      Options options;
      options.sanitizerType = mode;
      options.scrubRaw = false;
      auto writer = std::make_unique<StoreLogWriter>();
      const auto& entries = writer->getEntries();
      LogProcessor processor(options, std::move(writer));
      std::istringstream input(report + end + ": 48 byte(s) leaked in 2 allocation(s).\nThe program goes on.\n");
      processor.processStream(input);

      TEST_ASSERT(entries.size() == 2, "One entry per leak");
      TEST_ASSERT(entries[0].errorType == "Direct leak" && entries[0].rawContent == direct,
                  "Direct leak contains its own headline and frames");
      TEST_ASSERT(entries[1].errorType == "Indirect leak" && entries[1].rawContent == indirect,
                  "Indirect leak contains its own headline and frames");
      for (const auto& entry : entries) {
        TEST_ASSERT(entry.pid == 9, "Leak inherits the report PID");
        TEST_ASSERT(entry.isLeak() && entry.getSeverity() == LogEntry::Severity::Medium,
                    "Leak has Medium severity");
        TEST_ASSERT(entry.stackFrames.size() == 2 && entry.signature.starts_with(entry.errorType + '\n'),
                    "Leak has its own parsed frames and signature kind");
      }
    }
  }
  TEST_PASS("LeakSanitizer report");
  return true;
}

bool test_valgrind_paragraphs() {
  ValgrindParser parser;
  AsanParser asan;
  for (const std::string line : {"==1== ", "==1==", "==1== \r", "==1==\r",
                                 "==00:00:00:01.234 4711== \r"}) {
    TEST_ASSERT(parser.isBlockEnd(line), "A prefixed empty line ends a Valgrind block");
    TEST_ASSERT(!parser.isRelevant(line), "The empty line is no part of the block");
    TEST_ASSERT(!asan.isBlockEnd(line), "ASan ignores Valgrind block ends");
  }
  for (const std::string line : {"", "\r", "Program output", "==1== Unknown error"}) {
    TEST_ASSERT(!parser.isBlockEnd(line), "A block end needs a prefix and empty content");
  }
  for (const std::string line : {"==1==  Invalid read of size 4",
                                 "==1==    definitely lost: 8 bytes in 1 blocks",
                                 "==1==    at 0x1: f (Invalid write.c:1)",
                                 "==00:00:00:01.234 4711==      possibly lost: 0 bytes in 0 blocks"}) {
    TEST_ASSERT(!parser.isBlockStart(line), "An indented phrase continues the current block");
    TEST_ASSERT(parser.isRelevant(line), "The continuation is relevant");
  }
  const std::string last = "==1== ERROR SUMMARY: 1 errors from 1 contexts (suppressed: 0 from 0)";
  TEST_ASSERT(parser.isBlockEnd(last) && parser.isRelevant(last), "The last line of a process ends its block");
  TEST_ASSERT(!parser.mayContinue("==1== 1 errors in context 1 of 2:\n==1== Invalid read of size 4\n==1==    at 0x1: f (m.c:1)\n"),
              "Each error of the list that valgrind -s prints is a block of its own");
  TEST_ASSERT(parser.isBlockStart("==1==Invalid read of size 4"), "A headline may omit the space");
  TEST_ASSERT(parser.isBlockStart("==1== Thread 2: Invalid write of size 4"),
              "A thread ID can share the headline");
  TEST_ASSERT(parser.isRelevant("==1== 8 bytes in 1 blocks are definitely lost"),
              "The leak record headline is relevant");
  TEST_PASS("Valgrind paragraphs");
  return true;
}

bool test_asan_threads() {
  const std::string stacks = "    #0 0x1 in f a.c:1\n\nfreed by thread T9 here:\n    #0 0x2 in g a.c:2\n"
                             "READ of size 8 at 0x3 thread T9\n";
  const std::pair<std::string, std::optional<int32_t>> cases[] = {
      {"heap-buffer-overflow on address 0x1 at pc 0x2 bp 0x3 sp 0x4\nREAD of size 4 at 0x1 thread T0\n", 0},
      {"heap-use-after-free on address 0x1 at pc 0x2 bp 0x3 sp 0x4\nWRITE of size 4 at 0x1 thread T2 (Tom)\n", 2},
      {"attempting double-free on 0x1 in thread T13:\n", 13},
      {"SEGV on unknown address 0x1 (pc 0x2 bp 0x3 sp 0x4 T4)\n", 4},
      {"SEGV on unknown address 0x1 (pc 0x2 bp 0x3 sp 0x4 T-1)\n", std::nullopt},
      {"alloc-dealloc-mismatch (malloc vs operator delete) on 0x1\n", std::nullopt},
  };
  for (const auto& [head, tid] : cases) {
    TEST_ASSERT(AsanParser().parseBlock("==7==ERROR: AddressSanitizer: " + head + stacks).tid == tid,
                "The thread of " << head);
  }
  TEST_PASS("Threads of AddressSanitizer");
  return true;
}

int main() {
  bool all = true;
  all &= test_valgrind_parser();
  all &= test_asan_parser();
  all &= test_asan_threads();
  all &= test_auto_parser();
  all &= test_lsan_report();
  all &= test_valgrind_paragraphs();
  
  if (all) {
      std::cout << "All Parser Features Passed" << std::endl;
      return 0;
  }
  return 1;
}
