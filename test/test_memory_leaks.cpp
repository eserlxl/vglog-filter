// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "test_helpers.h"

// The leak records of Memcheck; its summaries are no entries
int main() {
  const std::string log =
      "==12345== Memcheck, a memory error detector\n"
      "==12345== Command: ./leak_app\n"
      "==12345== \n"
      "==12345== HEAP SUMMARY:\n"
      "==12345==     in use at exit: 88 bytes in 5 blocks\n"
      "==12345==   total heap usage: 6 allocs, 1 frees, 100 bytes allocated\n"
      "==12345== \n"
      "==12345== 40 bytes in 1 blocks are definitely lost in loss record 1 of 4\n"
      "==12345==    at 0x4C2AB80: malloc (vg_replace_malloc.c:309)\n"
      "==12345==    by 0x401200: alloc_def (leak.cpp:10)\n"
      "==12345== \n"
      "==12345== 24 bytes in 2 blocks are indirectly lost in loss record 2 of 4\n"
      "==12345==    at 0x4C2AB80: malloc (vg_replace_malloc.c:309)\n"
      "==12345==    by 0x401210: alloc_ind (leak.cpp:20)\n"
      "==12345== \n"
      "==12345== 16 bytes in 1 blocks are possibly lost in loss record 3 of 4\n"
      "==12345==    at 0x4C2AB80: malloc (vg_replace_malloc.c:309)\n"
      "==12345==    by 0x401220: alloc_pos (leak.cpp:30)\n"
      "==12345== \n"
      "==12345== 8 bytes in 1 blocks are still reachable in loss record 4 of 4\n"
      "==12345==    at 0x4C2AB80: malloc (vg_replace_malloc.c:309)\n"
      "==12345==    by 0x401230: alloc_reach (leak.cpp:40)\n"
      "==12345== \n"
      "==12345== LEAK SUMMARY:\n"
      "==12345==    definitely lost: 40 bytes in 1 blocks\n"
      "==12345==    indirectly lost: 24 bytes in 2 blocks\n"
      "==12345==      possibly lost: 16 bytes in 1 blocks\n"
      "==12345==    still reachable: 8 bytes in 1 blocks\n"
      "==12345==         suppressed: 0 bytes in 0 blocks\n"
      "==12345== \n"
      "==12345== ERROR SUMMARY: 3 errors from 3 contexts (suppressed: 0 from 0)\n";
  const auto entries = process_log(log);
  std::string kinds;
  for (const auto& entry : entries) {
    kinds += entry.kind() + ": " + std::string(LogEntry::severityName(entry.getSeverity())) + "\n";
  }
  bool ok = expect_text("kinds of leaks", kinds,
                        "definitely lost: Medium\nindirectly lost: Medium\npossibly lost: Medium\nstill reachable: Low\n");
  ok &= expect_text("leak records", outline(entries),
                    "1: 40 bytes in 1 blocks are definitely lost in loss record 1 of 4\n"
                    "  malloc @ vg_replace_malloc.c:309\n  alloc_def @ leak.cpp:10\n"
                    "1: 24 bytes in 2 blocks are indirectly lost in loss record 2 of 4\n"
                    "  malloc @ vg_replace_malloc.c:309\n  alloc_ind @ leak.cpp:20\n"
                    "1: 16 bytes in 1 blocks are possibly lost in loss record 3 of 4\n"
                    "  malloc @ vg_replace_malloc.c:309\n  alloc_pos @ leak.cpp:30\n"
                    "1: 8 bytes in 1 blocks are still reachable in loss record 4 of 4\n"
                    "  malloc @ vg_replace_malloc.c:309\n  alloc_reach @ leak.cpp:40\n");
  ok &= expect_text("no leaks", outline(process_log("==1== All heap blocks were freed -- no leaks are possible\n")), "");
  return ok ? 0 : 1;
}
