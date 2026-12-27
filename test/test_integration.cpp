// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "test_helpers.h"

// A whole log of Memcheck, with and without --unique and trimming
int main() {
  const std::string log =
      "==12345== Memcheck, a memory error detector\n"
      "==12345== Copyright (C) 2002-2022, and GNU GPL'd, by Julian Seward et al.\n"
      "==12345== Using Valgrind-3.22.0 and LibVEX; rerun with -h for copyright info\n"
      "==12345== Command: ./app\n"
      "==12345== \n"
      "==12345== Syscall param write(buf) points to uninitialised byte(s)\n"
      "==12345==    at 0x401000: early_write (init.cpp:5)\n"
      "==12345== \n"
      "==12345== Successfully downloaded debug\n"
      "==12345== Invalid read of size 4\n"
      "==12345==    at 0x401234: read_buf (app.cpp:10)\n"
      "==12345==    by 0x401245: run (app.cpp:40)\n"
      "==12345==  Address 0x5200010 is 0 bytes after a block of size 10 alloc'd\n"
      "==12345==    at 0x4C2AB80: malloc (vg_replace_malloc.c:309)\n"
      "==12345==    by 0x401200: run (app.cpp:35)\n"
      "==12345== \n"
      "==12345== Invalid read of size 4\n"
      "==12345==    at 0x401299: read_buf (app.cpp:10)\n"
      "==12345==    by 0x401245: run (app.cpp:40)\n"
      "==12345==  Address 0x5200080 is 0 bytes after a block of size 10 alloc'd\n"
      "==12345==    at 0x4C2AB80: malloc (vg_replace_malloc.c:309)\n"
      "==12345==    by 0x401200: run (app.cpp:35)\n"
      "==12345== \n"
      "==12345== Invalid write of size 4\n"
      "==12345==    at 0x401300: write_buf (app.cpp:25)\n"
      "==12345==    by 0x401245: run (app.cpp:42)\n"
      "==12345== \n"
      "==12345== HEAP SUMMARY:\n"
      "==12345==     in use at exit: 0 bytes in 0 blocks\n"
      "==12345==   total heap usage: 2 allocs, 2 frees, 20 bytes allocated\n"
      "==12345== \n"
      "==12345== All heap blocks were freed -- no leaks are possible\n"
      "==12345== \n"
      "==12345== For lists of detected and suppressed errors, rerun with: -s\n"
      "==12345== ERROR SUMMARY: 4 errors from 3 contexts (suppressed: 0 from 0)\n";
  const std::string early = "1: Syscall param write(buf) points to uninitialised byte(s)\n  early_write @ init.cpp:5\n";
  const std::string read = "1: Invalid read of size 4\n  read_buf @ app.cpp:10\n  run @ app.cpp:40\n"
                           "  malloc @ vg_replace_malloc.c:309\n  run @ app.cpp:35\n";
  const std::string write = "1: Invalid write of size 4\n  write_buf @ app.cpp:25\n  run @ app.cpp:42\n";
  const struct {
    const char* name;
    bool unique;
    bool trim;
    std::string expected;
  } cases[] = {
      {"everything", false, false, early + read + read + write},
      {"unique", true, false, early + read + write},
      {"trimmed", false, true, read + read + write},
      {"unique and trimmed", true, true, read + write},
  };
  bool ok = true;
  for (const auto& test : cases) {
    Options opt;
    opt.uniqueOutput = test.unique;
    opt.trim = test.trim;
    opt.markers = {std::string(DEFAULT_MARKER)};
    ok &= expect_text(test.name, outline(process_log(log, opt)), test.expected);
  }
  return ok ? 0 : 1;
}
