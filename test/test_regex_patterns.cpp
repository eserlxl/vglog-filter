// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "test_helpers.h"

// The filters that take a regular expression
int main() {
  const std::string log = "==12345== Invalid read of size 4\n"
                          "==12345==    at 0x401000: parse_item (parser.cpp:10)\n"
                          "==12345==    by 0x401010: main (main.cpp:5)\n"
                          "==12345== \n"
                          "==12345== Invalid write of size 8\n"
                          "==12345==    at 0x402000: write_item (writer.cpp:20)\n"
                          "==12345==    by 0x402010: helper (util.cpp:8)\n"
                          "==12345== \n"
                          "==12345== Conditional jump or move depends on uninitialised value(s)\n"
                          "==12345==    at 0x403000: check_item (checker.cpp:30)\n"
                          "==12345==    by 0x403010: main (main.cpp:9)\n"
                          "==12345== \n";
  const std::string read = "1: Invalid read of size 4\n  parse_item @ parser.cpp:10\n  main @ main.cpp:5\n";
  const std::string write = "1: Invalid write of size 8\n  write_item @ writer.cpp:20\n  helper @ util.cpp:8\n";
  const std::string jump = "1: Conditional jump or move depends on uninitialised value(s)\n"
                           "  check_item @ checker.cpp:30\n  main @ main.cpp:9\n";
  using Patterns = std::vector<std::string> FilterConfig::*;
  const struct {
    Patterns filter;
    const char* pattern;
    std::string expected;
  } cases[] = {
      {&FilterConfig::includeTypesRegex, "^Invalid (read|write)", read + write},
      {&FilterConfig::includeTypesRegex, "^read", ""},
      {&FilterConfig::excludeTypesRegex, "size 8$", read + jump},
      {&FilterConfig::excludeTypesRegex, "^Syscall", read + write + jump},
      {&FilterConfig::includeFunctionsRegex, "^(parse_item|helper)$", read + write},
      {&FilterConfig::includeFunctionsRegex, "^missing$", ""},
      {&FilterConfig::excludeFunctionsRegex, "^(check_item|helper)$", read},
      {&FilterConfig::includeStackPatterns, "writer\\.cpp:20\\)$", write},
      {&FilterConfig::excludeStackPatterns, "main\\.cpp:[0-9]+", write},
  };
  bool ok = true;
  for (const auto& test : cases) {
    Options opt;
    (opt.filter.*test.filter) = {test.pattern};
    ok &= expect_text(test.pattern, outline(process_log(log, opt)), test.expected);
    (opt.filter.*test.filter) = {"[unclosed"};
    if (!throws_runtime_error([&] { process_log("", opt); })) {
      std::cerr << "FAIL: the filter of " << test.pattern << " accepts a broken pattern\n";
      ok = false;
    }
  }
  return ok ? 0 : 1;
}
