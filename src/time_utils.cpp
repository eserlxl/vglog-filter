#include "time_utils.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <vector>

namespace time_utils {

namespace {

constexpr std::string_view DIGITS = "0123456789";

std::optional<int64_t> parseComponentSafe(std::string_view sv) {
  // At most nine digits, so that days in milliseconds cannot overflow.
  if (sv.size() > 9 || sv.find_first_not_of(DIGITS) != std::string_view::npos)
    return std::nullopt;
  int64_t val = 0;
  if (std::from_chars(sv.data(), sv.data() + sv.size(), val).ec != std::errc())
    return std::nullopt;
  return val;
}

std::optional<int64_t> parseSecondsMs(std::string_view sv) {
  const auto dot = sv.find('.');
  const auto secs = parseComponentSafe(sv.substr(0, dot));
  if (!secs || *secs >= 60)
    return std::nullopt;
  if (dot == std::string_view::npos)
    return *secs * 1000;

  std::string fraction(sv.substr(dot + 1));
  if (fraction.empty() || fraction.find_first_not_of(DIGITS) != std::string::npos)
    return std::nullopt;
  fraction.resize(3, '0'); // ".5" is 500 ms
  return (*secs * 1000) + *parseComponentSafe(fraction);
}

std::optional<int64_t> timestampToMsInternal(std::string_view ts) {
  if (ts.empty())
    return std::nullopt;

  // Split by ':'
  std::vector<std::string_view> parts;
  size_t start = 0;
  size_t pos = 0;
  while ((pos = ts.find(':', start)) != std::string_view::npos) {
    parts.push_back(ts.substr(start, pos - start));
    start = pos + 1;
  }
  parts.push_back(ts.substr(start));

  if (parts.size() < 2 || parts.size() > 4)
    return std::nullopt;

  int64_t days = 0, hours = 0, mins = 0, secMs = 0;

  if (parts.size() == 4) { // valgrind --time-stamp=yes: DD:HH:MM:SS.mmm since the start
    if (auto d = parseComponentSafe(parts[0])) days = *d; else return std::nullopt;
    parts.erase(parts.begin());
  }

  if (parts.size() == 3) {
    if (auto h = parseComponentSafe(parts[0])) hours = *h; else return std::nullopt;
    if (auto m = parseComponentSafe(parts[1])) mins = *m; else return std::nullopt;
    if (auto s = parseSecondsMs(parts[2])) secMs = *s; else return std::nullopt;
  } else {
    if (auto m = parseComponentSafe(parts[0])) mins = *m; else return std::nullopt;
    if (auto s = parseSecondsMs(parts[1])) secMs = *s; else return std::nullopt;
  }

  if (mins >= 60)
    return std::nullopt;

  return (days * 86400000) + (hours * 3600000) + (mins * 60000) + secMs;
}

} // namespace

std::string normalizeTimestamp(std::string_view ts) {
  // Try to find HH:MM:SS pattern for display/storage
  auto firstColon = ts.find(':');
  if (firstColon == std::string_view::npos)
    return std::string(ts);

  size_t start = firstColon;
  while (start > 0 && std::isdigit(static_cast<unsigned char>(ts[start - 1])))
    start--;

  size_t end = firstColon + 1;
  while (end < ts.size() &&
         (std::isdigit(static_cast<unsigned char>(ts[end])) || ts[end] == ':' || ts[end] == '.'))
    end++;

  return std::string(ts.substr(start, end - start));
}

int64_t timestampToMs(std::string_view ts) {
  auto res = timestampToMsInternal(ts);
  return res.value_or(-1);
}

std::optional<int64_t> timestampToMsSafe(std::string_view ts) {
  return timestampToMsInternal(ts);
}

bool isAfter(std::string_view ts, std::string_view reference) {
  auto tVal = timestampToMsSafe(normalizeTimestamp(ts));
  auto rVal = timestampToMsSafe(normalizeTimestamp(reference));
  
  // Lexicographical fallback if parsing fails (legacy behavior maintained but cleaned)
  if (!tVal || !rVal) {
    // If numeric parsing fails, verify format before string compare?
    // String compare fails for "9:00" vs "10:00".
    // Safe fallback: return false to be conservative?
    return false; 
  }
    
  return *tVal > *rVal;
}

bool isBefore(std::string_view ts, std::string_view reference) {
  auto tVal = timestampToMsSafe(normalizeTimestamp(ts));
  auto rVal = timestampToMsSafe(normalizeTimestamp(reference));
  
  if (!tVal || !rVal)
    return false;
    
  return *tVal < *rVal;
}

} // namespace time_utils
