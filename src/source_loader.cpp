#include "source_loader.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <system_error>

SourceLoader::SourceLoader() {
  std::error_code ec;
  baseDir = std::filesystem::current_path(ec); // holds no symbolic links
}

std::vector<std::string> SourceLoader::loadContext(const std::string& path, int line,
                                                   int contextLines) {
  if (line <= 0 || contextLines <= 0)
    return {};

  const auto shown = std::string_view(path).substr(0, path.find('\r')); // which begins a line for a CI service
  std::error_code ec;
  const auto resolved = std::filesystem::canonical(baseDir / path, ec);
  if (ec || !std::filesystem::is_regular_file(resolved, ec)) {
    if (!warnedMissing && ec == std::errc::no_such_file_or_directory) {
      std::cerr << "Warning: No source context: " << shown << " is not in the current directory.\n";
      warnedMissing = true;
    }
    return {};
  }

  const bool outside = baseDir.empty() || std::ranges::mismatch(baseDir, resolved).in1 != baseDir.end();
  // A log can name any file, and hidden ones such as .git/config and .env can hold secrets.
  if (outside || resolved.native().find("/.", baseDir.native().size() - 1) != std::string::npos) {
    if (!warnedOutsideBaseDir) {
      std::cerr << "Warning: Skipping source context " << (outside ? "outside the current directory" : "in a hidden file")
                << " (" << shown << ").\n";
      warnedOutsideBaseDir = true;
    }
    return {};
  }

  const auto slice = [line, contextLines](const CachedFile& file) -> std::vector<std::string> {
    const int count = static_cast<int>(file.lines.size());
    if (line > count)
      return {};

    // Source line numbers start at 1.
    const int first = std::max(0, line - 1 - contextLines);
    const int end = std::min(count, line + contextLines);
    return {file.lines.begin() + first, file.lines.begin() + end};
  };

  const std::string cacheKey = resolved.string();
  if (auto it = fileCache.find(cacheKey); it != fileCache.end())
    return slice(it->second);

  std::ifstream file(resolved);
  if (!file.is_open())
    return {};

  CachedFile source;
  std::string content;
  while (std::getline(file, content)) {
    source.sizeBytes += content.size() + 1; // +1 for newline approximation
    if (content.ends_with('\r')) content.pop_back();
    source.lines.push_back(std::move(content));
  }

  if (source.sizeBytes > MAX_CACHE_BYTES)
    return slice(source);

  while (currentCacheSize + source.sizeBytes > MAX_CACHE_BYTES && !fileCache.empty()) {
    auto it = fileCache.begin();
    currentCacheSize -= it->second.sizeBytes;
    fileCache.erase(it);
  }
  currentCacheSize += source.sizeBytes;
  return slice(fileCache.emplace(cacheKey, std::move(source)).first->second);
}
