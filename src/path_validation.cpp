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
// basic shell/meta chars
inline constexpr std::string_view DANGEROUS_CHARS = "`$(){}[]|&;<>\"'\\";
} // namespace

std::string sanitize_path_for_file_access(std::string_view input_path) {
  if (input_path.empty() || input_path.contains('\0')) {
    throw std::runtime_error("Invalid path: empty or contains null bytes.");
  }
  if (input_path.find_first_of(DANGEROUS_CHARS) != std::string_view::npos) {
    throw std::runtime_error("Path contains dangerous characters: " + std::string{input_path});
  }
  if (input_path.front() == '/' || input_path.substr(1).starts_with(":/")) { // also C:/
    throw std::runtime_error("Absolute paths are not allowed for security reasons: " + std::string{input_path});
  }
  if (input_path.find("..") != std::string_view::npos) {
    throw std::runtime_error("Path traversal attempt detected: " + std::string{input_path});
  }
  if (input_path == "-") throw std::runtime_error("Cannot open '-' as a file");
  return std::string{input_path};
}

std::ifstream safe_ifstream(std::string_view filename) {
  const auto path = sanitize_path_for_file_access(filename);
  std::ifstream ifs(path, std::ios::in);
  ifs.exceptions(std::ios::badbit);
  if (!ifs.is_open()) {
    throw std::runtime_error("Failed to open file: " + std::string(filename) + ": " + std::strerror(errno));
  }
  return ifs;
}

std::FILE* safe_fopen(std::string_view filename, const char* mode) {
  const auto path = sanitize_path_for_file_access(filename);
  std::FILE* fp = std::fopen(path.c_str(), mode);
  if (fp == nullptr) {
    throw std::runtime_error("Failed to open file: " + std::string(filename) + ": " + std::strerror(errno));
  }
  return fp;
}

} // namespace path_validation
