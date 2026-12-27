#include "log_processor.h"
#include "log_writer.h"
#include "options.h"
#include "test_helpers.h"

#include <filesystem>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;

void test_rotation() {
  std::string out_base = "test_rotate.log";
  // Cleanup
  if (fs::exists(out_base))
    fs::remove(out_base);
  if (fs::exists(out_base + ".1"))
    fs::remove(out_base + ".1");

  Options opt;
  opt.outputFile = out_base;
  opt.trim = false;
  opt.rotation.rotateSizeMb = 1; // 1 MB
  opt.rotation.rotateBackups = 1;

  LogWriter writer(opt);
  LogProcessor processor(opt, writer);

  std::string big_chunk(1024 * 10, 'A'); // 10KB
  // Write 110 chunks = 1.1 MB
  for (int i = 0; i < 110; ++i) {
    std::istringstream in("==123== Error " + std::to_string(i) + "\n==123==    at " + big_chunk +
                          "\n");
    processor.processStream(in);
  }

  // Check files
  // out_base should exist (current). size ~ 0.1 MB
  // out_base.1 should exist (rotated). size ~ 1.0 MB

  auto s1 = fs::file_size(out_base);
  bool rotated = fs::exists(out_base + ".1");

  std::cout << "Current file size: " << s1 << "\n";
  if (rotated) {
    std::cout << "Rotated file size: " << fs::file_size(out_base + ".1") << "\n";
  }

  if (!rotated) {
    std::cerr << "Rotation failed! Backup file not created.\n";
    exit(1);
  }

  // Cleanup
  fs::remove(out_base);
  fs::remove(out_base + ".1");
}

int main() {
  try {
    test_rotation();
    std::cout << "test_rotation_strict passed\n";
  } catch (const std::exception& e) {
    std::cerr << "Test failed: " << e.what() << "\n";
    return 1;
  }
  return 0;
}
