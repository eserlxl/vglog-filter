#include "source_loader.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {

bool isInsideDir(const std::filesystem::path& path, const std::filesystem::path& dir) {
  return !dir.empty() &&
         std::mismatch(dir.begin(), dir.end(), path.begin(), path.end()).first == dir.end();
}

} // namespace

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

  if (!isInsideDir(resolved, baseDir)) {
    if (!warnedOutsideBaseDir) {
      std::cerr << "Warning: Skipping source context outside the current directory (" << path
                << ").\n";
      warnedOutsideBaseDir = true;
    }
    return {};
  }

  const std::string cacheKey = resolved.string();
  const std::vector<std::string>* pLines = nullptr;
  std::vector<std::string> tempLines;

  if (auto it = fileCache.find(cacheKey); it != fileCache.end()) {
    pLines = &it->second.lines;
  } else {
    // Not in cache, try to load
    std::ifstream file(resolved);
    if (!file.is_open())
      return {};

    std::vector<std::string> loaded;
    std::size_t sz = 0;
    std::string content;
    while (std::getline(file, content)) {
      sz += content.size() + 1; // +1 for newline approximation
      if (content.ends_with('\r')) content.pop_back();
      loaded.push_back(std::move(content));
    }

    // Decide whether to cache
    evictIfNeeded(sz);

    if (sz <= MAX_CACHE_BYTES) {
      CachedFile cf;
      cf.lines = std::move(loaded);
      cf.sizeBytes = sz;

      currentCacheSize += sz;
      auto res = fileCache.emplace(cacheKey, std::move(cf));
      pLines = &res.first->second.lines;
    } else {
      // Too big to cache, use temporary
      tempLines = std::move(loaded);
      pLines = &tempLines;
    }
  }

  if (!pLines || line > static_cast<int>(pLines->size()))
    return {};

  std::vector<std::string> result;
  // 1-based indexing for 'line' argument
  int startIdx = std::max(0, line - contextLines - 1);
  int endIdx = std::min(static_cast<int>(pLines->size()) - 1, line + contextLines - 1);

  if (startIdx <= endIdx) {
    result.reserve(static_cast<std::size_t>(endIdx - startIdx + 1));
    for (int i = startIdx; i <= endIdx; ++i) {
      result.push_back((*pLines)[static_cast<std::size_t>(i)]);
    }
  }

  return result;
}

void SourceLoader::evictIfNeeded(std::size_t requiredBytes) {
  if (requiredBytes > MAX_CACHE_BYTES)
    return; // Can't fit anyway
  while (currentCacheSize + requiredBytes > MAX_CACHE_BYTES && !fileCache.empty()) {
    // Simple eviction: remove first element
    auto it = fileCache.begin();
    currentCacheSize -= it->second.sizeBytes;
    fileCache.erase(it);
  }
}
