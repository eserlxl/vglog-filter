#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace json_utils {

namespace detail {

std::size_t utf8_multibyte_length(std::string_view text);

} // namespace detail

[[nodiscard]] std::string escape_string(std::string_view s);

} // namespace json_utils
