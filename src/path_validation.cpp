// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "path_validation.h"

#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <string>

namespace path_validation {

namespace {
inline constexpr char NULL_BYTE = '\0';
inline constexpr std::string_view STDIN_MARKER{"-"};

// basic shell/meta chars
inline constexpr std::string_view DANGEROUS_CHARS = "`$(){}[]|&;<>\"'\\";

[[nodiscard]] bool starts_drive(std::string_view s) noexcept {
  // Windows drive: C:\ or C:/
  return s.size() > 2 && s[1] == ':' && (s[2] == '/' || s[2] == '\\');
}

} // namespace

std::string sanitize_path_for_file_access(std::string_view input_path) {
  if (input_path.empty() || input_path.find(NULL_BYTE) != std::string_view::npos) {
    throw std::runtime_error("Invalid path: empty or contains null bytes.");
  }
  if (input_path.find_first_of(DANGEROUS_CHARS) != std::string_view::npos) {
    throw std::runtime_error("Path contains dangerous characters: " + std::string{input_path});
  }
  if (input_path.front() == '/' || starts_drive(input_path)) {
    throw std::runtime_error("Absolute paths are not allowed for security reasons: " + std::string{input_path});
  }
  // Disallow traversal tokens
  if (input_path.find("..") != std::string_view::npos) {
    throw std::runtime_error("Path traversal attempt detected: " + std::string{input_path});
  }
  return std::string{input_path};
}

std::filesystem::path validate_and_canonicalize(std::string_view input_path) {
  if (input_path == STDIN_MARKER) {
    return std::filesystem::path(STDIN_MARKER);
  }
  // Only the path's spelling is checked. A symbolic link can lead outside the current directory.
  return (std::filesystem::current_path() / sanitize_path_for_file_access(input_path)).lexically_normal();
}

std::ifstream safe_ifstream(std::string_view filename) {
  if (filename == STDIN_MARKER) {
    throw std::runtime_error("Cannot open '-' as a file");
  }
  const auto path = validate_and_canonicalize(filename);
  std::ifstream ifs(path, std::ios::in);
  ifs.exceptions(std::ios::badbit);
  if (!ifs.is_open()) {
    throw std::runtime_error("Failed to open file: " + std::string(filename) + ": " + std::strerror(errno));
  }
  return ifs;
}

std::FILE* safe_fopen(std::string_view filename, const char* mode) {
  if (filename == STDIN_MARKER) {
    throw std::runtime_error("Cannot open '-' as a file");
  }
  const auto path = validate_and_canonicalize(filename);
  std::FILE* fp = std::fopen(path.c_str(), mode);
  if (fp == nullptr) {
    throw std::runtime_error("Failed to open file: " + std::string(filename) + ": " + std::strerror(errno));
  }
  return fp;
}

} // namespace path_validation
