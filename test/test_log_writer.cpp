#include "json/json_parser.h"
#include "log_entry.h"
#include "log_writer.h"
#include "options.h"
#include "test_helpers.h"

#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

bool test_writer_basic() {
  std::string filename = "test_writer_basic.log";
  if (fs::exists(filename))
    fs::remove(filename);

  Options opt;
  opt.outputFile = filename;
  opt.jsonOutput = false;

  {
    LogWriter writer(opt);
    LogEntry entry;
    entry.rawContent = "Raw Content Line";
    writer.writeEntry(entry);
  }

  std::string content = read_file_to_string(filename);
  TEST_ASSERT(content == "Raw Content Line\n", "Should write raw content with newline");

  fs::remove(filename);
  TEST_PASS("test_writer_basic");
  return true;
}

bool test_writer_json() {
  std::string filename = "test_writer_json.log";
  if (fs::exists(filename))
    fs::remove(filename);

  Options opt;
  opt.outputFile = filename;
  opt.jsonOutput = true;
  opt.detailedJson = true;

  {
    LogWriter writer(opt);
    LogEntry entry;
    entry.rawContent = "RawContent";
    entry.signature = "Sig";
    entry.errorType = "ErrType";
    entry.pid = 123;
    entry.timestamp = "12:00:00";
    entry.stackTrace.push_back("Frame1");
    writer.writeEntry(entry);
  }

  std::string content = read_file_to_string(filename);

  // Simple check for JSON structure
  TEST_ASSERT(content.find("\"type\":\"record\"") != std::string::npos, "JSON type missing");
  TEST_ASSERT(content.find("\"raw\":\"RawContent\"") != std::string::npos, "JSON raw missing");
  TEST_ASSERT(content.find("\"pid\":123") != std::string::npos, "JSON pid missing");
  TEST_ASSERT(content.find("\"timestamp\":\"12:00:00\"") != std::string::npos,
              "JSON timestamp missing");
  TEST_ASSERT(content.find("\"errorType\":\"ErrType\"") != std::string::npos,
              "JSON errorType missing");

  fs::remove(filename);
  TEST_PASS("test_writer_json");
  return true;
}

bool test_writer_rotation() {
  std::string filename = "test_writer_rot.log";
  // Clean up potential leftovers
  if (fs::exists(filename))
    fs::remove(filename);
  if (fs::exists(filename + ".1"))
    fs::remove(filename + ".1");

  Options opt;
  opt.outputFile = filename;
  opt.rotation.rotateSizeMb = 1; // 1MB
  opt.rotation.rotateBackups = 1;

  // Mock size check override or use small size?
  // Since rotateSizeMb is size_t mb, min is 1MB.
  // We can't easily test rotation without writing > 1MB.
  // We can't change LogWriter impl to accept bytes easily without changing interface.
  // Let's write 1MB+ of data.

  {
    LogWriter writer(opt);
    std::string big_chunk(1024 * 1024 + 100, 'A'); // > 1MB
    writer.writeRaw(big_chunk);
    // Next write should trigger rotation
    writer.writeRaw("Trigger");
  }

  TEST_ASSERT(fs::exists(filename), "Current log should exist");
  TEST_ASSERT(fs::exists(filename + ".1"), "Backup log should exist");

  uintmax_t size_backup = fs::file_size(filename + ".1");
  uintmax_t size_current = fs::file_size(filename);

  TEST_ASSERT(size_backup > 1024 * 1024, "Backup should contain the big chunk");
  TEST_ASSERT(size_current < 1024, "Current should contain only the trigger");

  fs::remove(filename);
  fs::remove(filename + ".1");
  TEST_PASS("test_writer_rotation");
  return true;
}

bool test_writer_write_error() {
  std::fflush(stdout);
  const int fullFd = ::open("/dev/full", O_WRONLY);
  TEST_ASSERT(fullFd >= 0, "Should open /dev/full");
  const int savedStdout = ::dup(STDOUT_FILENO);
  TEST_ASSERT(savedStdout >= 0, "Should dup stdout");

  struct StdoutGuard {
    int saved;
    int target;
    ~StdoutGuard() {
      std::clearerr(stdout);
      ::dup2(saved, STDOUT_FILENO);
      ::close(saved);
      ::close(target);
    }
  } guard{savedStdout, fullFd};

  TEST_ASSERT(::dup2(fullFd, STDOUT_FILENO) >= 0, "Should redirect stdout to /dev/full");

  bool threwOnWrite = false;
  try {
    Options opt;
    LogWriter writer(opt);
    LogEntry entry;
    entry.rawContent = "==1== Invalid read of size 4\n";
    writer.writeEntry(entry);
  } catch (const std::runtime_error&) {
    threwOnWrite = true;
  }

  std::clearerr(stdout);
  bool threwOnFlush = false;
  try {
    Options opt;
    LogWriter writer(opt);
    std::fputc('x', stdout);
    writer.flush();
  } catch (const std::runtime_error&) {
    threwOnFlush = true;
  }

  std::clearerr(stdout);
  bool threwOnJsonArrayInit = false;
  try {
    Options opt;
    opt.jsonOutput = true;
    opt.jsonArray = true;
    LogWriter writer(opt);
    static_cast<void>(writer);
  } catch (const std::runtime_error&) {
    threwOnJsonArrayInit = true;
  }

  // Restore stdout before printing PASS/FAIL
  std::clearerr(stdout);
  ::dup2(savedStdout, STDOUT_FILENO);

  TEST_ASSERT(threwOnWrite, "writeEntry should throw on write error");
  TEST_ASSERT(threwOnFlush, "flush should throw on flush error");
  TEST_ASSERT(threwOnJsonArrayInit, "JSON array writer should throw when '[' cannot be written");

  TEST_PASS("test_writer_write_error");
  return true;
}

bool test_writer_rotation_backup_dir() {
  const std::string filename = "test_writer_rot_dir.log";
  const std::string backupDir = filename + ".1";
  std::error_code ec;
  fs::remove_all(filename, ec);
  fs::remove_all(backupDir, ec);
  TEST_ASSERT(fs::create_directory(backupDir), "Should create blocking backup directory");

  Options opt;
  opt.outputFile = filename;
  opt.rotation.rotateSizeMb = 1;
  opt.rotation.rotateBackups = 1;

  bool threw = false;
  size_t entriesWritten = 0;
  const std::string body(1022, 'A');
  const size_t entrySize = body.size() + 2; // body + '\n' (in rawContent) + '\n' (entry separator)
  try {
    LogWriter writer(opt);
    LogEntry entry;
    entry.rawContent = body + "\n";
    for (int i = 0; i < 1100; ++i) {
      writer.writeEntry(entry);
      ++entriesWritten;
    }
  } catch (const std::runtime_error&) {
    threw = true;
  }

  TEST_ASSERT(threw, "Rotation should throw when backup path is a directory");
  TEST_ASSERT(fs::exists(filename), "Output file should still exist after failed rotation");
  TEST_ASSERT(fs::file_size(filename) == entriesWritten * entrySize,
              "Failed rotation must preserve all previously written entries");
  TEST_ASSERT(fs::file_size(filename) > 1000000,
              "Failed rotation must not discard previously written data");

  fs::remove_all(filename, ec);
  fs::remove_all(backupDir, ec);
  TEST_PASS("test_writer_rotation_backup_dir");
  return true;
}

bool test_writer_github_annotations() {
  const std::string filename = "test_writer_gh.log";
  fs::remove(filename);

  Options opt;
  opt.outputFile = filename;
  opt.githubActions = true;

  {
    LogWriter writer(opt);

    // 1. Entry with file + line and characters requiring escaping
    LogEntry withFile;
    withFile.errorType = "Invalid read: a,b%1\r\n";
    withFile.rawContent = "==1== Invalid read 100%\r\n==1==    f (dir:1/f,1%2.c:42)\n";
    withFile.stackFrames.push_back({"f (dir:1/f,1%2.c:42)", "", "f", "dir:1/f,1%2.c:42"});
    writer.writeEntry(withFile);

    // 2. Entry without frames but known severity
    LogEntry noFile;
    noFile.errorType = "Invalid read of size 4";
    noFile.rawContent = "==1== Invalid read of size 4\n";
    writer.writeEntry(noFile);

    // 3. Entry with frame that has no line number (e.g. shared library)
    LogEntry noLine;
    noLine.errorType = "Invalid write of size 4";
    noLine.rawContent = "==1== Invalid write of size 4\n==1==    f (in /lib/libc.so.6)\n";
    noLine.stackFrames.push_back({"f (in /lib/libc.so.6)", "", "f", "in /lib/libc.so.6"});
    writer.writeEntry(noLine);

    // 4. Banner/summary: no frames and unknown severity -> no annotation
    LogEntry summary;
    summary.errorType = "HEAP SUMMARY:";
    summary.rawContent = "==1== HEAP SUMMARY:\n";
    writer.writeEntry(summary);
  }

  const std::string content = read_file_to_string(filename);
  fs::remove(filename);

  TEST_ASSERT(content.find("::error file=dir%3A1/f%2C1%252.c,line=42,"
                           "title=Invalid read%3A a%2Cb%251%0D%0A::==1== Invalid read 100%25%0D\n") !=
                  std::string::npos,
              "Annotation with file should escape properties and message");
  TEST_ASSERT(content.find("::error title=Invalid read of size 4::==1== Invalid read of size 4\n") !=
                  std::string::npos,
              "Annotation without file should omit leading comma");
  TEST_ASSERT(content.find("::error,title=") == std::string::npos,
              "Annotation must never contain ::error,title=");
  TEST_ASSERT(content.find("::error title=Invalid write of size 4::==1== Invalid write of size 4\n") !=
                  std::string::npos,
              "Frame without line number should omit file and line");
  TEST_ASSERT(content.find("title=HEAP SUMMARY") == std::string::npos,
              "Summary without frames and with unknown severity should get no annotation");

  TEST_PASS("test_writer_github_annotations");
  return true;
}

bool test_writer_color_frames() {
  const std::string filename = "test_writer_color.log";
  fs::remove(filename);

  Options opt;
  opt.outputFile = filename;
  opt.colorMode = ColorMode::Always;

  {
    LogWriter writer(opt);

    LogEntry entry;
    entry.errorType = "Invalid read of size 4";
    entry.rawContent = "==1== Invalid read of size 4\n"
                       "==1==    f (f.c:1)\n"
                       "==1==  Address  is 0 bytes after a block\n"
                       "==1==    g (g.c:2)\n";
    entry.stackFrames.push_back({"", "", "emptyRaw", "x.c:1"});
    entry.stackFrames.push_back({"f (f.c:1)", "", "f", "f.c:1"});
    entry.stackFrames.push_back({"g (g.c:2)", "", "g", "g.c:2"});
    writer.writeEntry(entry);

    LogEntry banner;
    banner.errorType = "HEAP SUMMARY:";
    banner.rawContent = "==1== HEAP SUMMARY:\n";
    writer.writeEntry(banner);
  }

  const std::string content = read_file_to_string(filename);
  fs::remove(filename);

  TEST_ASSERT(content.find("\033[31m==1== Invalid read of size 4\033[0m\n") != std::string::npos,
              "First line with known severity should be red");
  TEST_ASSERT(content.find("\033[32m==1==    f (f.c:1)\033[0m\n") != std::string::npos,
              "Scrubbed stack frame should be green");
  TEST_ASSERT(content.find("\033[32m==1==    g (g.c:2)\033[0m\n") != std::string::npos,
              "Subsequent stack frame should be green");
  TEST_ASSERT(content.find("\n==1==  Address  is 0 bytes after a block\n") != std::string::npos,
              "Non-frame line should not be colored");
  TEST_ASSERT(content.find("\033[31m==1== HEAP SUMMARY:") == std::string::npos,
              "Unknown severity header should not be red");

  TEST_PASS("test_writer_color_frames");
  return true;
}

bool test_writer_rotated_json_array() {
  const std::string base = "test_writer_rot_json.out";
  std::error_code ec;
  fs::remove(base, ec);
  for (int i = 1; i <= 9; ++i) {
    fs::remove(base + "." + std::to_string(i), ec);
  }

  constexpr size_t totalEntries = 2000;
  Options opt;
  opt.outputFile = base;
  opt.jsonOutput = true;
  opt.jsonArray = true;
  opt.rotation.rotateSizeMb = 1;
  opt.rotation.rotateBackups = 9;

  {
    LogWriter writer(opt);
    for (size_t i = 0; i < totalEntries; ++i) {
      const std::string padding(i == 0 ? 2'000'000 : 1000, 'x'); // the first one fills a file alone
      LogEntry entry;
      entry.rawContent = "Entry " + std::to_string(i) + " " + padding + "\n";
      entry.signature = "sig_" + std::to_string(i);
      writer.writeEntry(entry);
    }
  }

  std::vector<std::string> files;
  if (fs::exists(base)) {
    files.push_back(base);
  }
  for (int i = 1; i <= 9; ++i) {
    const std::string backup = base + "." + std::to_string(i);
    if (fs::exists(backup)) {
      files.push_back(backup);
    }
  }

  TEST_ASSERT(files.size() >= 2, "JSON array output should rotate into multiple files");

  size_t parsedCount = 0;
  for (const auto& path : files) {
    const std::string text = read_file_to_string(path);
    TEST_ASSERT(!text.empty() && text.front() == '[' && text.back() == ']',
                "Every rotated JSON array file must start with '[' and end with ']'");
    const auto parsed = json::Parser::parse(text);
    TEST_ASSERT(parsed.has_value() && parsed->isArray(),
                "Every rotated JSON array file must be valid JSON");
    TEST_ASSERT(!parsed->arrayVal.empty(), "Rotation must not leave an empty file");
    parsedCount += parsed->arrayVal.size();
    fs::remove(path, ec);
  }

  TEST_ASSERT(parsedCount == totalEntries,
              "Rotated JSON array files must contain every written entry");

  TEST_PASS("test_writer_rotated_json_array");
  return true;
}

int main() {
  bool passed = true;
  passed &= test_writer_basic();
  passed &= test_writer_json();
  passed &= test_writer_rotation();
  passed &= test_writer_write_error();
  passed &= test_writer_rotation_backup_dir();
  passed &= test_writer_github_annotations();
  passed &= test_writer_color_frames();
  passed &= test_writer_rotated_json_array();

  if (passed) {
    std::cout << "All LogWriter tests passed\n";
    return 0;
  } else {
    std::cerr << "Some LogWriter tests failed\n";
    return 1;
  }
}
