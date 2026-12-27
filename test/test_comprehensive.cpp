// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "test_helpers.h"

// Names and paths with blanks, brackets and letters outside ASCII
int main() {
  const std::pair<std::string, std::string> frames[] = {
      {"std::map<std::string, std::vector<std::pair<int, double>>>::at(std::string const&)", "include/map_wrap.hpp:42"},
      {"Buffer<int>::operator[](unsigned long)", "src/buffer.hpp:18"},
      {"Ptr<Node>::operator->() const", "src/ptr.hpp:29"},
      {"Accumulator::operator()(int, int)", "src/acc.cpp:7"},
      {"run(int)::{lambda(int)#1}::operator()(int) const", "src/runner.cpp:55"}, // g++
      {"run(int)::$_0::operator()(int) const", "src/runner.cpp:60"},             // clang
      {"prüfe_größe(int)", "src/données/über_café.cpp:99"},
      {"вычислить_сумму(double)", "src/модуль/файл.cpp:14"},
  };
  std::string log = "==12345== Invalid read of size 4\n";
  std::string expected = "1: Invalid read of size 4\n";
  for (const auto& [function, location] : frames) {
    log += "==12345==    by 0x401234: " + function + " (" + location + ")\n";
    expected += "  " + function + " @ " + location + "\n";
  }
  bool ok = true;
  for (const bool scrub : {true, false}) {
    Options opt;
    opt.scrubRaw = scrub;
    ok &= expect_text(scrub ? "scrubbed frames" : "raw frames", outline(process_log(log, opt)), expected);
  }
  return ok ? 0 : 1;
}
