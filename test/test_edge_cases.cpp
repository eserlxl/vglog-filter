// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "test_helpers.h"

// Frames without a place, line ends of Windows and logs that stop in the middle
int main() {
  const struct {
    const char* name;
    bool scrub;
    const char* log;
    const char* expected;
  } cases[] = {
      {"scrubbed frame without a place", true,
       "==12345== Invalid read of size 4\n==12345==    at 0x401234: ???\n==12345== \n",
       "1: Invalid read of size 4\n  ??? @ \n"},
      {"raw frames without a place", false,
       "==12345== Invalid read of size 4\n"
       "==12345==    at 0x401234: ???\n"
       "==12345==    by 0x401245: bare_symbol\n"
       "==12345== \n",
       "1: Invalid read of size 4\n  ??? @ \n  bare_symbol @ \n"},
      {"line ends of Windows, a marker and a thread", true,
       "==12345== Invalid write of size 1\r\n"
       "==12345==    at 0x401000: ignored (old.cpp:1)\r\n"
       "==12345== \r\n"
       "==12345== Successfully downloaded debug\r\n"
       "==12345== Thread 2:\r\n"
       "==12345== Invalid read of size 4\r\n"
       "==12345==    at 0x401234: win_fn (win.cpp:12)\r\n"
       "==12345==    by 0x401250: main (win.cpp:4)\r\n"
       "==12345== \r\n",
       "2: Invalid read of size 4\n  win_fn @ win.cpp:12\n  main @ win.cpp:4\n"},
      {"no newline at the end", true,
       "==12345== Invalid write of size 8\n==12345==    at 0x401500: tail_fn (tail.cpp:99)",
       "1: Invalid write of size 8\n  tail_fn @ tail.cpp:99\n"},
  };
  bool ok = true;
  for (const auto& test : cases) {
    Options opt;
    opt.scrubRaw = test.scrub;
    opt.markers = {std::string(DEFAULT_MARKER)};
    ok &= expect_text(test.name, outline(process_log(test.log, opt)), test.expected);
  }
  return ok ? 0 : 1;
}
