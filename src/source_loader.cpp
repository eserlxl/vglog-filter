#include "source_loader.h"
#include "file_utils.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <system_error>

std::string fromTopFolder(std::string_view path) {
  auto file = std::filesystem::path(path).lexically_normal();
  if (file.native().starts_with("../")) {
    // ../project/src/a.c leads back here if the build folder lies beside the project.
    std::error_code ec;
    const auto top = std::filesystem::current_path(ec);
    const auto written = (top / file).lexically_normal();
    if (std::filesystem::exists(written, ec)) file = written.lexically_relative(top);
  }
  std::string_view result = file.native();
  while (result.starts_with("../")) result.remove_prefix(3);
  return std::string(result);
}

SourceLoader::SourceLoader() {
  std::error_code ec;
  baseDir = std::filesystem::current_path(ec); // holds no symbolic links
}

std::vector<std::string> SourceLoader::loadContext(const std::string& path, int line,
                                                   int contextLines) {
  if (line <= 0 || contextLines <= 0)
    return {};

  const auto slice = [line, contextLines](const std::vector<std::string>& lines) -> std::vector<std::string> {
    const int count = static_cast<int>(lines.size());
    if (line > count)
      return {};

    // Source line numbers start at 1.
    const int first = std::max(0, line - 1 - contextLines);
    const int end = std::min(count, line + contextLines);
    return {lines.begin() + first, lines.begin() + end};
  };

  if (const auto it = fileCache.find(path); it != fileCache.end()) return slice(it->second);

  const auto shown = std::string_view(path).substr(0, path.find('\r')); // which begins a line for a CI service
  std::error_code ec;
  auto resolved = std::filesystem::canonical(baseDir / path, ec);
  if (ec && path.contains("../")) resolved = std::filesystem::canonical(baseDir / fromTopFolder(path), ec);
  if (ec || !std::filesystem::is_regular_file(resolved, ec)) {
    if (!warnedMissing && ec == std::errc::no_such_file_or_directory) {
      endProgressLine();
      std::cerr << "Warning: No source context: " << shown << " is not in the current directory.\n";
      warnedMissing = true;
    }
    return {};
  }

  const bool outside = baseDir.empty() || std::ranges::mismatch(baseDir, resolved).in1 != baseDir.end();
  // A log can name any file, and hidden ones such as .git/config and .env can hold secrets.
  if (outside || resolved.native().find("/.", baseDir.native().size() - 1) != std::string::npos) {
    if (!warnedOutsideBaseDir) {
      endProgressLine();
      std::cerr << "Warning: Skipping source context " << (outside ? "outside the current directory" : "in a hidden file")
                << " (" << shown << ").\n";
      warnedOutsideBaseDir = true;
    }
    return {};
  }

  std::ifstream file(resolved);
  if (!file.is_open())
    return {};

  std::vector<std::string> source;
  std::size_t size = 0;
  std::string content;
  while (std::getline(file, content)) {
    size += content.size() + 1; // +1 for newline approximation
    if (content.ends_with('\r')) content.pop_back();
    source.push_back(std::move(content));
  }

  if (size > MAX_CACHE_BYTES)
    return slice(source);

  if (currentCacheSize + size > MAX_CACHE_BYTES) {
    fileCache.clear();
    currentCacheSize = 0;
  }
  currentCacheSize += size;
  return slice(fileCache.emplace(path, std::move(source)).first->second);
}
