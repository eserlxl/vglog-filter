// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#pragma once

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace path_validation {

// Rejects absolute paths, ".." and shell characters, and returns the path as an absolute one below the CWD.
// Checks only the text: symbolic links are not resolved here, and they may lead out of the CWD.
// The literal "-" is treated as stdin sentinel and returned as-is.
[[nodiscard]] std::filesystem::path validate_and_canonicalize(std::string_view input_path);

// Sanitizes and validates a path string, returning a path string safe to open.
[[nodiscard]] std::string sanitize_path_for_file_access(std::string_view input_path);

// Safely opens an ifstream after validating the path (exceptions enabled).
[[nodiscard]] std::ifstream safe_ifstream(std::string_view filename);

// Safely opens a C stdio FILE* after validating the path. Caller must fclose().
[[nodiscard]] std::FILE* safe_fopen(std::string_view filename, const char* mode = "r");

} // namespace path_validation
