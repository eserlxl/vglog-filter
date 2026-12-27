// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "test_helpers.h"

// Every field of one entry
bool test_fields() {
  const std::string log = "==00:00:01.250 12345== Thread 2:\n"
                          "==00:00:01.250 12345== Invalid read of size 4\n"
                          "==00:00:01.250 12345==    at 0x401234: helper (app.cpp:42)\n"
                          "==00:00:01.250 12345==    by 0x401290: main (app.cpp:10)\n"
                          "==00:00:01.250 12345==  Address 0x5200040 is 0 bytes after a block of size 16 alloc'd\n"
                          "==00:00:01.250 12345==    at 0x4C2AB80: malloc (vg_replace_malloc.c:309)\n"
                          "==00:00:01.250 12345==    by 0x401100: main (app.cpp:8)\n";
  Options opt;
  opt.scrubRaw = false; // the addresses stay
  const auto entries = process_log(log, opt);
  TEST_ASSERT(entries.size() == 1, "one entry expected\n" << outline(entries));
  const auto& entry = entries[0];
  std::ostringstream fields;
  fields << "process " << entry.pid << ", thread " << entry.tid.value_or(0) << ", time "
         << entry.timestamp.value_or("none") << ", " << LogEntry::severityName(entry.getSeverity())
         << ", first stack " << entry.firstStackSize << ", source lines " << entry.sourceContext.size()
         << "\ntype: " << entry.errorType << "\nsignature: " << entry.signature;
  for (const auto& line : entry.stackTrace) fields << "line: " << line << '\n';
  for (const auto& frame : entry.stackFrames) {
    fields << "frame: " << frame.raw << " | " << frame.address << " | " << frame.function << " | " << frame.location
           << '\n';
  }
  const bool sameText = expect_text("raw text", entry.rawContent, log);
  return expect_text("fields", fields.str(),
                     "process 12345, thread 2, time 00:00:01.250, High, first stack 2, source lines 0\n"
                     "type: Invalid read of size 4\n"
                     "signature: Invalid read of size 4\nhelper (app.cpp:LINE)\n"
                     "line: at 0x401234: helper (app.cpp:42)\n"
                     "line: by 0x401290: main (app.cpp:10)\n"
                     "line: Address 0x5200040 is 0 bytes after a block of size 16 alloc'd\n"
                     "line: at 0x4C2AB80: malloc (vg_replace_malloc.c:309)\n"
                     "line: by 0x401100: main (app.cpp:8)\n"
                     "frame: at 0x401234: helper (app.cpp:42) | 0x401234 | helper | app.cpp:42\n"
                     "frame: by 0x401290: main (app.cpp:10) | 0x401290 | main | app.cpp:10\n"
                     "frame: at 0x4C2AB80: malloc (vg_replace_malloc.c:309) | 0x4C2AB80 | malloc | "
                     "vg_replace_malloc.c:309\n"
                     "frame: by 0x401100: main (app.cpp:8) | 0x401100 | main | app.cpp:8\n") && sameText;
}

int main() {
  bool ok = test_fields();
  ok &= expect_text("empty input", outline(process_log("")), "");
  ok &= expect_text("only blanks", outline(process_log("   \n\t\r\n  \n")), "");
  ok &= expect_text("no errors",
                    outline(process_log("output of the program\n"
                                        "==12345== Memcheck, a memory error detector\n"
                                        "==12345== Command: ./app\n"
                                        "==12345== \n"
                                        "==12345== ERROR SUMMARY: 0 errors from 0 contexts (suppressed: 0 from 0)\n")),
                    "");

  // A thread without an error is no entry, and with --strict it is a fault of the log.
  const std::string thread = "==12345== Thread 2:\n";
  Options strict;
  strict.strictMode = true;
  ok &= expect_text("lone thread line", outline(process_log(thread)), "");
  if (!throws_runtime_error([&] { process_log(thread, strict); })) {
    std::cerr << "FAIL: --strict accepts a lone thread line\n";
    ok = false;
  }
  return ok ? 0 : 1;
}
