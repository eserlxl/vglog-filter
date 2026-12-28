// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include <iostream>
#include <fstream>
#include <string_view>
#include <vector>
#include <filesystem>
#include <exception>
#include <path_validation.h>
#include "test_helpers.h"

bool test_invalid_paths() {
    std::cout << "\n=== Testing invalid paths ===" << std::endl;

    constexpr std::string_view paths[] = {
        "/etc/passwd", "../secret.txt", {"file\0.txt", 9},
        "file`with`backticks.txt", "file$(with)shell.txt"
    };
    for (const auto path : paths) {
        TEST_ASSERT(throws_runtime_error([&] { (void)path_validation::sanitize_path_for_file_access(path); }),
                    "Accepted invalid path: " << path);
    }

    return true;
}


int main() {
    std::cout << "Running path validation tests..." << std::endl;
    
    bool all_passed = true;
    
    all_passed &= test_invalid_paths();
    
    if (all_passed) {
        std::cout << "\n✅ All path validation tests passed!" << std::endl;
        return 0;
    } else {
        std::cout << "\n❌ Some path validation tests failed!" << std::endl;
        return 1;
    }
}
