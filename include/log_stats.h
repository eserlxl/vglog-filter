// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>

// Basic processing statistics
struct LogStats {
  std::size_t linesRead = 0;
  std::size_t bytesProcessed = 0;
  std::size_t blocksFound = 0;
  std::size_t uniqueBlocks = 0;
  std::size_t filteredCount = 0;
  std::size_t parseErrors = 0;
  std::unordered_map<std::string, std::size_t> errorCounts;
  std::unordered_map<int32_t, std::size_t> errorCountsByPid;
  std::unordered_map<int32_t, std::size_t> errorCountsByTid;

  [[nodiscard]] auto reportCounts() const {
    return std::array{std::pair{"Lines Processed", linesRead},
                      std::pair{"Blocks Found", blocksFound},
                      std::pair{"Unique Errors", uniqueBlocks},
                      std::pair{"Filtered Out", filteredCount}};
  }
};
