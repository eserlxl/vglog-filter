#include "time_utils.h"

#include <array>
#include <cctype>
#include <charconv>
#include <ranges>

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

} // namespace

std::optional<int64_t> timestampToMsSafe(std::string_view ts) {
  std::array<std::string_view, 4> parts;
  size_t count = 0;
  for (auto part : std::views::split(ts, ':')) {
    if (count == parts.size())
      return std::nullopt;
    parts[count++] = std::string_view(part);
  }
  if (count < 2)
    return std::nullopt;

  const auto secMs = parseSecondsMs(parts[count - 1]);
  const auto mins = parseComponentSafe(parts[count - 2]);
  const auto hours = count >= 3 ? parseComponentSafe(parts[count - 3]) : 0;
  const auto days = count == 4 ? parseComponentSafe(parts[0]) : 0;
  if (!secMs || !mins || *mins >= 60 || !hours || !days)
    return std::nullopt;

  return (*days * 86400000) + (*hours * 3600000) + (*mins * 60000) + *secMs;
}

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

bool isAfter(std::string_view ts, std::string_view reference) {
  return isBefore(reference, ts);
}

bool isBefore(std::string_view ts, std::string_view reference) {
  auto tVal = timestampToMsSafe(normalizeTimestamp(ts));
  auto rVal = timestampToMsSafe(normalizeTimestamp(reference));
  return tVal && rVal && *tVal < *rVal;
}

} // namespace time_utils
