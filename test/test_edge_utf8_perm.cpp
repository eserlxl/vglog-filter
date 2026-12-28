// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "test_helpers.h"
#include "file_utils.h"
#include "log_writer.h"

// Text of a file that cannot be read to its end: the Nth try to read behind the text fails.
class BreakingBuffer : public std::stringbuf {
public:
  BreakingBuffer(const std::string& text, bool canSeek, int tries)
      : std::stringbuf(text, std::ios::in), seekable(canSeek), triesLeft(tries) {}

protected:
  int_type underflow() override {
    const auto next = std::stringbuf::underflow();
    if (next == traits_type::eof() && --triesLeft == 0) throw std::runtime_error("read error");
    return next;
  }
  pos_type seekoff(off_type offset, std::ios::seekdir from, std::ios::openmode which) override {
    return seekable ? std::stringbuf::seekoff(offset, from, which) : pos_type(off_type(-1));
  }

private:
  bool seekable;
  int triesLeft;
};

// A read error is an error of the program, and the entries before it are still written.
bool test_read_error(const char* name, bool seekable, int tries) {
  BreakingBuffer buffer("==12345== Invalid write of size 4\n"
                        "==12345==    at 0x400900: early_fn (early.cpp:1)\n"
                        "==12345== \n"
                        "==12345== Successfully downloaded debug\n"
                        "==12345== Invalid read of size 4\n"
                        "==12345==    at 0x401000: kept_fn (app.cpp:10)\n"
                        "==12345== \n",
                        seekable, tries);
  std::istream in(&buffer);
  Options opt;
  opt.markers = {std::string(DEFAULT_MARKER)};
  StoreLogWriter writer;
  LogProcessor processor(opt, writer);
  TEST_ASSERT(throws_runtime_error([&] { processor.processStream(in); }), name << " is not reported");
  return expect_text(name, outline(writer.getEntries()), "1: Invalid read of size 4\n  kept_fn @ app.cpp:10\n");
}

int main() {
  bool ok = test_read_error("read error in the search for the marker", true, 1);
  ok &= test_read_error("read error behind the marker", true, 2);
  ok &= test_read_error("read error on a pipe", false, 1);
  for (const bool trim : {true, false}) {
    Options opt;
    opt.trim = trim;
    opt.markers = {std::string(DEFAULT_MARKER)};
    LogWriter writer(opt);
    std::ifstream folder(".");
    if (!throws_runtime_error([&] { LogProcessor(opt, writer).processStream(folder); })) {
      std::cerr << "FAIL: a folder is read as a log\n";
      ok = false;
    }
  }
  return ok ? 0 : 1;
}
