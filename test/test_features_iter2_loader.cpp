// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "source_loader.h"
#include <fstream>
#include <iostream>
#include <string>
#include <filesystem>

bool test_cache_limit() {
    SourceLoader loader;
    const std::string files[] = {"large_1.txt", "large_2.txt", "large_3.txt",
                                 "small_1.txt", "small_2.txt", "huge.txt"};
    const std::string longLine(1024 * 1024 - 1, 'x');
    bool ok = true;

    auto writeFile = [&](int index, const std::string& first, int megabytes) {
        std::ofstream out(files[index]);
        out << first << "\nsecond\n";
        for (int i = 0; i < megabytes; ++i) out << longLine << "\n";
    };
    auto check = [&](int index, const std::string& first) {
        const auto actual = loader.loadContext(files[index], 1, 1);
        const std::vector<std::string> expected = {first, "second"};
        if (actual != expected) {
            std::cerr << "FAIL: " << files[index] << " expected [" << first
                      << ", second], got [";
            for (const auto& line : actual) std::cerr << line << ", ";
            std::cerr << "]\n";
            ok = false;
        }
    };

    for (int i = 0; i < 2; ++i) {
        writeFile(i, "old", 20);
        check(i, "old");
        writeFile(i, "new", 0);
    }
    check(0, "old");
    check(1, "old");
    writeFile(2, "large", 40);
    check(2, "large");
    // The second one first: reading a file again also makes room, and could push out one that had wrongly stayed.
    check(1, "new");
    check(0, "new");
    for (int i = 3; i < 5; ++i) {
        writeFile(i, "old", 0);
        check(i, "old");
        writeFile(i, "new", 0);
    }
    // A file above the limit is not kept, and it does not push out the others.
    writeFile(5, "huge", 51);
    check(5, "huge");
    check(3, "old");
    check(4, "old");

    for (const auto& file : files) std::filesystem::remove(file);
    if (ok) std::cout << "PASS: SourceLoader Cache Limit\n";
    return ok;
}

int main() {
    return test_cache_limit() ? 0 : 1;
}
