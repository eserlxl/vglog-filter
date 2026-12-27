// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "log_entry.h"
#include "log_filter.h"
#include "options.h"
#include "test_helpers.h"
#include <iostream>
#include <regex>
#include <string>
#include <vector>

bool test_time_filtering_logic() {
  // Test LogFilter with time options
  FilterConfig config;
  config.timeAfter = "12:00:00";
  config.timeBefore = "13:00:00";
  LogFilter filter(config);

  LogEntry early;
  early.timestamp = "11:59:59.999";
  early.errorType = "Error";

  LogEntry late;
  late.timestamp = "13:00:01.000";
  late.errorType = "Error";

  LogEntry middle;
  middle.timestamp = "12:30:00.000";
  middle.errorType = "Error";

  LogEntry no_time;
  no_time.errorType = "Error";

  if (filter.shouldKeep(early)) {
    std::cout << "FAIL: Early entry should be rejected\n";
    return false;
  }
  if (filter.shouldKeep(late)) {
    std::cout << "FAIL: Late entry should be rejected\n";
    return false;
  }
  if (!filter.shouldKeep(middle)) {
    std::cout << "FAIL: Middle entry should be kept\n";
    return false;
  }
  if (filter.shouldKeep(no_time)) {
    std::cout << "FAIL: No-time entry should be rejected when time filter active\n";
    return false;
  }

  std::cout << "PASS: Time filtering logic\n";
  return true;
}

bool test_stack_pattern_inclusion() {
  FilterConfig config;
  config.includeStackPatterns = {"my_func", "special_.*_handler"};
  LogFilter filter(config);

  LogEntry match1;
  match1.errorType = "Error";
  match1.stackTrace = {"at 0x123: my_func (file.c:1)"};

  LogEntry match2;
  match2.errorType = "Error";
  match2.stackTrace = {"at 0x456: special_io_handler (file.c:2)"};

  LogEntry no_match;
  no_match.errorType = "Error";
  no_match.stackTrace = {"at 0x789: other_func (file.c:3)"};

  if (!filter.shouldKeep(match1)) {
    std::cout << "FAIL: match1 should be kept\n";
    return false;
  }
  if (!filter.shouldKeep(match2)) {
    std::cout << "FAIL: match2 should be kept\n";
    return false;
  }
  if (filter.shouldKeep(no_match)) {
    std::cout << "FAIL: no_match should be rejected\n";
    return false;
  }

  std::cout << "PASS: Stack pattern inclusion logic\n";
  return true;
}

int main() {
  std::cout << "Running Iteration 1 Feature Tests...\n";
  bool pass = true;
  pass &= test_time_filtering_logic();
  pass &= test_stack_pattern_inclusion();
  // Color and StatsJson functionality is in LogWriter, which prints to file/stdout.
  // Hard to unit test without mocking file system or capturing stdout.

  return pass ? 0 : 1;
}
