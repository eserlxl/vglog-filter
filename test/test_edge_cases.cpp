// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "test_helpers.h"

// Frames without a place, line ends of Windows, logs that stop in the middle and lines behind other text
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
      {"output of the program in front of a headline and a thread", true,
       "a == 1, row 99==1== Invalid read of size 4\n==1==    at 0x1: f (f.c:1)\n==1== \n"
       "=====1== Thread 2:\n==1== Invalid write of size 4\n==1==    at 0x2: g (g.c:2)\na==1==\n"
       "a==b==1== Some new error\n==1==    at 0x3: h (h.c:3)\n",
       "1: Invalid read of size 4\n  f @ f.c:1\n2: Invalid write of size 4\n  g @ g.c:2\n2: Some new error\n  h @ h.c:3\n"},
      {"a coloured headline behind output of the program", true,
       "x\033[31m==1== Invalid read\033[0m\n==1==    at 0x1: f (f.c:1)\n", "1: Invalid read\n  f @ f.c:1\n"},
      {"a prefix in front of every line", true,
       "3: ==1== Some new error\n3: ==1==    at 0x1: f (f.c:1)\n3: ==1==\n"
       "3: ==1== Another ==7== error\n3: ==1==    at 0x2: g (g.c:2)\n",
       "1: Some new error\n  f @ f.c:1\n1: Another ==7== error\n  g @ g.c:2\n"},
      {"an unknown instruction below a warning", false,
       "==1== Warning: set address range perms: large range [0x1, 0x2) (noaccess)\n"
       "==1== valgrind: Unrecognised instruction at address 0x3.\n==1==    at 0x3: f (f.c:1)\n==1== \n",
       "1: valgrind: Unrecognised instruction at address 0x3.\n  f @ f.c:1\n"},
      {"the name of a former tool of Valgrind", true, "==1== ThreadSanitizer, a data race detector\n==1== \n", ""},
      {"an annotation in front of its error", true,
       "::error file=f.c,line=1,title=Invalid read::==1== Invalid read\n==1== Invalid read\n==1==    f (f.c:1)\n",
       "1: Invalid read\n  f @ f.c:1\n"},
      {"times behind a prefix", true,
       "3: ==00:00:00:01.500 1== Some new error\n3: ==00:00:00:01.500 1==    at 0x1: f (f.c:1)\n3: ==00:00:00:01.500 1==\n"
       "3: ==00:00:00:02.000 1== Another error\n3: ==00:00:00:02.000 1==    at 0x2: g (g.c:2)\n",
       "1: Some new error\n  f @ f.c:1\n1: Another error\n  g @ g.c:2\n"},
      {"annotations and a record behind a prefix", true,
       "3: ::error file=f.c,line=1,title=Invalid read::==1== Invalid read\n"
       "2026-12-28T00:00:00.0000000Z ##[error]==1== Invalid read\n"
       "3: {\"type\":\"record\",\"raw\":\"==1== Invalid read\\n==1==    f (f.c:1)\"}\n"
       ":: ==1== Invalid read\n:: ==1==    at 0x1: f (f.c:1)\n",
       "1: Invalid read\n  f @ f.c:1\n"},
      {"an annotation between two threads", true,
       "==1== Thread 1:\n##[error]==1== Invalid read\n==1== Thread 2:\n==1== Invalid read\n==1==    at 0x1: f (f.c:1)\n",
       "2: Invalid read\n  f @ f.c:1\n"},
      {"annotations of sanitizer reports", true,
       "::error title=heap-use-after-free::==5==ERROR: AddressSanitizer: heap-use-after-free on address 0x1\n"
       "==5==ERROR: AddressSanitizer: heap-use-after-free on address 0x1\n    #0 0x2 in f /src/f.c:1:2\n\n"
       "##[error]==6==ERROR: AddressSanitizer: SEGV on unknown address 0x1\n"
       "==6==ERROR: AddressSanitizer: SEGV on unknown address 0x1\n    #0 0x2 in g /src/g.c:2:3\n",
       "0: heap-use-after-free\n  f @ /src/f.c:1:2\n0: SEGV\n  g @ /src/g.c:2:3\n"},
      {"frames of a sanitizer without addresses", true,
       "==5==ERROR: AddressSanitizer: attempting double-free on 0x1 in thread T0:\n"
       "    #0 free\n    #1 in f src/f.c:1\n    #2 g(int, char*) src/g.c:2:3\n    #3 ... in main src/main.c:4\n",
       "0: double-free\n  free @ \n  f @ src/f.c:1\n  g(int, char*) @ src/g.c:2:3\n  main @ src/main.c:4\n"},
      {"blanks in the names and folders of Windows", true,
       "==5==ERROR: AddressSanitizer: heap-use-after-free on address 0x1\n"
       "    #0 0x7ff6 in Box<int>::get(int) C:\\Users\\Ada Smith\\app.cpp:7\n"
       "    #1 0x7ff6 in `anonymous namespace'::check C:\\my dir\\a.cpp:3\n",
       "0: heap-use-after-free\n  Box<int>::get(int) @ C:\\Users\\Ada Smith\\app.cpp:7\n"
       "  `anonymous namespace'::check @ C:\\my dir\\a.cpp:3\n"},
      {"lines that a CI service has marked", true,
       "##[error]==1== Some new error\n##[error]==1==    at 0x1: f (f.c:1)\n##[error]==1== \n"
       "##[error]==1== 8 bytes in 1 blocks are definitely lost in loss record 1 of 1\n##[error]==1== \n"
       "##[error]==1== Invalid read\n==1==    at 0x2: g (g.c:2)\n",
       "1: Some new error\n  f @ f.c:1\n1: 8 bytes in 1 blocks are definitely lost in loss record 1 of 1\n"
       "1: Invalid read\n  g @ g.c:2\n"},
      {"a number between equal signs in a sanitizer report", true,
       "==5==ERROR: AddressSanitizer: heap-use-after-free on address 0x1 at pc 0x2 bp 0x3 sp 0x4\n"
       "READ of size 4 at 0x1 thread T0\na==7==b\n    #0 0x2 in f /src/f.c:1:2\n"
       "SUMMARY: AddressSanitizer: heap-use-after-free /src/f.c:1:2 in f\n",
       "0: heap-use-after-free\n  f @ /src/f.c:1:2\n"},
      {"a prefix in front of every line of a sanitizer report", true,
       "3: ==5==ERROR: LeakSanitizer: detected memory leaks\n3:\n"
       "3: Direct leak of 8 byte(s) in 1 object(s) allocated from:\n3:     #0 0x2 in f /src/f.c:1:2\n3:\n"
       "3: Indirect leak of 4 byte(s) in 1 object(s) allocated from:\n3:     #0 0x2 in g /src/g.c:2:3\n3:\n"
       "3: SUMMARY: AddressSanitizer: 12 byte(s) leaked in 2 allocation(s).\n3: x==6==ERROR: LeakSanitizer: detected memory leaks\n"
       "3: Direct leak of 8 byte(s) in 1 object(s) allocated from:\n3:     #0 0x2 in h /src/h.c:3:4\n",
       "0: Direct leak\n  f @ /src/f.c:1:2\n0: Indirect leak\n  g @ /src/g.c:2:3\n0: Direct leak\n  h @ /src/h.c:3:4\n"},
      {"times in front of a sanitizer report", true,
       "2026-12-28T00:00:09.0000000Z ##[error]==5==ERROR: AddressSanitizer: heap-use-after-free on address 0x1\n"
       "2026-12-28T00:00:10.0000000Z     #0 0x2 in f /src/f.c:1:2\n"
       "2026-12-28T00:00:10.0000000Z SUMMARY: AddressSanitizer: heap-use-after-free /src/f.c:1:2 in f\n"
       "2026-12-28T00:00:10.0000000Z     #1 0x3 in main /src/f.c:9:2\n"
       "==6==ERROR: AddressSanitizer: SEGV on unknown address 0x1\n    #0 0x2 in g /src/g.c:2:3\n",
       "0: heap-use-after-free\n  f @ /src/f.c:1:2\n0: SEGV\n  g @ /src/g.c:2:3\n"},
      {"times in front of a report that names its program", true, // log_exe_name=1
       "10:00:01 ==app==5==ERROR: LeakSanitizer: detected memory leaks\n10:00:01 \n"
       "10:00:01 Direct leak of 8 byte(s) in 1 object(s) allocated from:\n10:00:02     #0 0x2 in f /src/f.c:1:2\n",
       "0: Direct leak\n  f @ /src/f.c:1:2\n"},
      {"other text in front of a report that names its program", true,
       "a.log:==app==5==ERROR: LeakSanitizer: detected memory leaks\na.log:\n"
       "a.log:Direct leak of 8 byte(s) in 1 object(s) allocated from:\na.log:    #0 0x2 in f /src/f.c:1:2\n"
       "[ci]==app==6==ERROR: LeakSanitizer: detected memory leaks\n[ci]\n"
       "[ci]Direct leak of 8 byte(s) in 1 object(s) allocated from:\n[ci]    #0 0x2 in g /src/g.c:2:3\n"
       "job\t==app==7==ERROR: LeakSanitizer: detected memory leaks\njob\t\n"
       "job\tDirect leak of 8 byte(s) in 1 object(s) allocated from:\njob\t    #0 0x2 in h /src/h.c:3:4\n",
       "0: Direct leak\n  f @ /src/f.c:1:2\n0: Direct leak\n  g @ /src/g.c:2:3\n0: Direct leak\n  h @ /src/h.c:3:4\n"},
      {"two equal signs in the text in front of a report", true,
       "[os==linux]==5==ERROR: LeakSanitizer: detected memory leaks\n[os==linux]\n"
       "[os==linux]Direct leak of 8 byte(s) in 1 object(s) allocated from:\n[os==linux]    #0 0x2 in f /src/f.c:1:2\n",
       "0: Direct leak\n  f @ /src/f.c:1:2\n"},
      {"times without the zeros at their end", true,
       "2026-12-28T00:00:09.1230001Z ==5==ERROR: LeakSanitizer: detected memory leaks\n2026-12-28T00:00:09.123Z \n"
       "2026-12-28T00:00:09.1231Z Direct leak of 8 byte(s) in 1 object(s) allocated from:\n"
       "2026-12-28T00:00:09.12320001Z     #0 0x2 in f /src/f.c:1:2\n"
       "2026-12-28T00:00:09.1234Z\n2026-12-28T00:00:09.1235Z     #1 0x3 in output behind an empty line\n"
       "2026-12-28T00:00:10.2Z Direct leak of 4 byte(s) in 1 object(s) allocated from:\n"
       "2026-12-28T00:00:10.21Z     #0 0x2 in g /src/g.c:2:3\n",
       "0: Direct leak\n  f @ /src/f.c:1:2\n0: Direct leak\n  g @ /src/g.c:2:3\n"},
      {"times with blanks in front", true,
       "[    9.5] ==5==ERROR: LeakSanitizer: detected memory leaks\n[    9.6] \n"
       "[   10.1] Direct leak of 8 byte(s) in 1 object(s) allocated from:\n[   10.2]     #0 0x2 in f /src/f.c:1:2\n",
       "0: Direct leak\n  f @ /src/f.c:1:2\n"},
      {"a report without the margin of the one before", true,
       "    ==5==ERROR: AddressSanitizer: SEGV on unknown address 0x1\n        #0 0x2 in f /src/f.c:1:2\n"
       "    SUMMARY: AddressSanitizer: SEGV\n"
       "ERROR: AddressSanitizer: SEGV on unknown address 0x1\n    #0 0x2 in g /src/g.c:2:3\n",
       "0: SEGV\n  f @ /src/f.c:1:2\n0: SEGV\n  g @ /src/g.c:2:3\n"},
      {"a report with a longer prefix than the one before", true,
       "10:00 ==5==ERROR: AddressSanitizer: SEGV on unknown address 0x1\n10:00     #0 0x2 in f /src/f.c:1:2\n"
       "10:00 SUMMARY: AddressSanitizer: SEGV\n"
       "10:01 3: ==6==ERROR: AddressSanitizer: SEGV on unknown address 0x1\n10:01 3:     #0 0x2 in g /src/g.c:2:3\n",
       "0: SEGV\n  f @ /src/f.c:1:2\n0: SEGV\n  g @ /src/g.c:2:3\n"},
      {"leaks without the headline of their report", true,
       "Direct leak of 1 pipe is no error\nIndirect leak of 8 byte(s) in 1 object(s) allocated from:\n    #0 0x2 in f /src/f.c:1:2\n\n",
       "0: Indirect leak\n  f @ /src/f.c:1:2\n"},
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
