#include "log_processor.h"
#include "parsers/valgrind_parser.h"
#include "parsers/asan_parser.h"
#include "store_log_writer.h"
#include "test_helpers.h"
#include <iostream>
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
  
  TEST_PASS("AsanParser");
  return true;
}

bool test_auto_parser() {
  Options options;
  options.jobs = 2;
  auto writer = std::make_unique<StoreLogWriter>();
  const auto& entries = writer->getEntries();
  LogProcessor processor(options, std::move(writer));
  const std::string separator = "=================================================================";
  processor.processLines({
      "==1== Invalid read of size 4", separator, "==1==    at 0x1: read (a.c:1)",
      separator, "==2==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x123",
      "    #0 0x123 in f a.c:5:10",
      "==3== Invalid write of size 4", "==3==    at 0x1: write (a.c:2)",
      separator, "==4==ERROR: AddressSanitizer: heap-use-after-free on address 0x456",
      "    #0 0x456 in g a.c:9:3", separator,
  });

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
  TEST_ASSERT(entries[1].signature == "    #0 0xADDR in f a.c:5:10\n", "Canonical ASan signature");

  processor.processLines({"==5== Error", "==5==    at 0x1: f (a.c:3)"});
  TEST_ASSERT(entries.size() == 5 && entries[4].pid == 5 && entries[4].errorType == "Error",
              "Each input starts with Valgrind");
  TEST_PASS("Auto parser");
  return true;
}

int main() {
  bool all = true;
  all &= test_valgrind_parser();
  all &= test_asan_parser();
  all &= test_auto_parser();
  
  if (all) {
      std::cout << "All Parser Features Passed" << std::endl;
      return 0;
  }
  return 1;
}
