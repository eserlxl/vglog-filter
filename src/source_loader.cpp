#include "source_loader.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

SourceLoader::SourceLoader() {
  std::error_code ec;
  baseDir = std::filesystem::current_path(ec); // holds no symbolic links
}

std::vector<std::string> SourceLoader::loadContext(const std::string& path, int line,
                                                   int contextLines) {
  if (line <= 0 || contextLines <= 0)
    return {};

  std::error_code ec;
  const auto resolved = std::filesystem::canonical(baseDir / path, ec);
  if (ec || !std::filesystem::is_regular_file(resolved, ec))
    return {};

  if (baseDir.empty() || std::ranges::mismatch(baseDir, resolved).in1 != baseDir.end()) {
    if (!warnedOutsideBaseDir) {
      std::cerr << "Warning: Skipping source context outside the current directory (" << path
                << ").\n";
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
