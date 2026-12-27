#include "log_writer.h"
#include "test_helpers.h"

#include <filesystem>

// JSON Lines: one object in each line and nothing around them. test_json_writer.cpp checks the array.
int main() {
  const std::string path = "test_lines.json";
  Options opt;
  opt.outputFile = path;
  opt.jsonOutput = true;
  {
    LogWriter writer(opt);
    for (const std::string number : {"1", "2"}) {
      LogEntry entry;
      entry.rawContent = "Raw" + number;
      entry.signature = "Sig" + number;
      writer.writeEntry(entry);
    }
  } // closes the file
  const bool ok = expect_text("JSON Lines", read_file_to_string(path),
                              R"({"type":"record","raw":"Raw1","signature":"Sig1"})" "\n"
                              R"({"type":"record","raw":"Raw2","signature":"Sig2"})" "\n");
  std::filesystem::remove(path);
  return ok ? 0 : 1;
}
