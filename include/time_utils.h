#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace time_utils {

// Accept MM:SS, HH:MM:SS and Valgrind's elapsed DD:HH:MM:SS, all with optional fractional seconds.
std::optional<int64_t> timestampToMsSafe(std::string_view ts);

// False for unreadable timestamps so the filter keeps those entries.
bool isBefore(std::string_view ts, std::string_view reference);

} // namespace time_utils
