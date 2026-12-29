#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

/// The file as seen from the top folder of the project. A compiler that runs in a build folder writes ../src/a.c or
/// /project/build/../src/a.c, which is src/a.c or /project/src/a.c.
[[nodiscard]] std::string fromTopFolder(std::string_view path);

class SourceLoader {
public:
  SourceLoader();

  // Load context lines around a specific line in a file inside the starting directory.
  // Returns empty vector if file cannot be read, lies outside the directory, or line is invalid.
  // Caches file content for subsequent accesses.
  std::vector<std::string> loadContext(const std::string& path, int line, int contextLines);

private:
  std::filesystem::path baseDir;
  bool warnedMissing = false;
  bool warnedOutsideBaseDir = false;
  std::map<std::string, std::vector<std::string>> fileCache;
  std::size_t currentCacheSize = 0;
  // 50 MB limit
  static constexpr std::size_t MAX_CACHE_BYTES = 50 * 1024 * 1024;
};
