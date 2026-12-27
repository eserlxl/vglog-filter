#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace time_utils {

// Cuts the time out of a text: the digits before the first colon and all digits, colons and dots after it, so that
// "day 01:02:03" gives "01:02:03". Neither checks nor reformats it; a text without a colon comes back as it is.
std::string normalizeTimestamp(std::string_view ts);

// Returns -1 on failure (for compat), but prefer safely parsing
int64_t timestampToMs(std::string_view ts);

/**
 * @brief Safely parses a timestamp, returning std::nullopt on failure.
 */
std::optional<int64_t> timestampToMsSafe(std::string_view ts);

/**
 * @brief Checks if a timestamp is after a reference.
 */
bool isAfter(std::string_view ts, std::string_view reference);

/**
 * @brief Checks if a timestamp is before a reference.
 */
bool isBefore(std::string_view ts, std::string_view reference);

} // namespace time_utils
