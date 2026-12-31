// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include <iostream>
#include <string>
#include <string_view>
#include "test_helpers.h"
#include <canonicalization.h>

using namespace canonicalization;

bool test_trim_views() {
    std::cout << "\n=== Testing trim_view ===" << std::endl;

    TEST_ASSERT(trim_view("  hello  ") == "hello", "trim_view: leading and trailing spaces");
    TEST_ASSERT(trim_view("\t\nhello\r\n") == "hello", "trim_view: mixed whitespace");
    TEST_ASSERT(trim_view("hello") == "hello", "trim_view: no whitespace");
    TEST_ASSERT(trim_view("  ") == "", "trim_view: all spaces");
    TEST_ASSERT(trim_view("") == "", "trim_view: empty string");
    TEST_ASSERT(trim_view("  h e l l o  ") == "h e l l o", "trim_view: internal spaces");

    TEST_PASS("trim_view tests completed");
    return true;
}

bool test_canon_function() {
    std::cout << "\n=== Testing canon() function ===" << std::endl;

    // Test case 1: Basic Valgrind line with all elements
    std::string input1 = "   at 0x12345678: std::vector<int>::operator[] (vector.cpp:123)[0]";
    std::string expected1 = "at 0xADDR: std::vector<T>::operator[] (vector.cpp:LINE)[]";
    TEST_ASSERT(canon(input1) == expected1, "Canon: basic valgrind line");

    // Test case 2: Multiple addresses, line numbers, templates, arrays
    std::string input2 = "Invalid read of size 4 at 0xABCDEF: func<char>(file.c:45)[1] by 0x12345: main";
    std::string expected2 = "Invalid read of size 4 at 0xADDR: func<T>(file.c:LINE)[] by 0xADDR: main";
    TEST_ASSERT(canon(input2) == expected2, "Canon: multiple elements");

    TEST_ASSERT(canon("f<int>(int) (/src/<stdin>:12)") == "f<T>(int) (/src/<stdin>:LINE)", "Canon: code from a pipe");
    // Rust writes the type in front of the function. Without it Parser::new() and Lexer::new() of a file are the same.
    TEST_ASSERT(canon("by 0x4: <app::Parser>::new (lib.rs:5)") == "by 0xADDR: <app::Parser>::new (lib.rs:LINE)", "Canon: type of Rust");
    TEST_ASSERT(canon("<app::List<u8> as core::ops::Add<u8>>::add::<i8>") == "<app::List<T> as core::ops::Add<T>>::add::<T>", "Canon: trait of Rust");
    TEST_ASSERT(canon("<fn() -> u8 as app::Run<u8>>::run") == "<fn() -> u8 as app::Run<T>>::run", "Canon: function type of Rust");
    TEST_ASSERT(canon("bool operator< <int>(A<int>)") == "bool operator< <T>(A<T>)", "Canon: template arguments behind an operator");
    TEST_ASSERT(canon("<<app::Parser>::new::Guard as core::ops::drop::Drop>::drop") == "<<app::Parser>::new::Guard as core::ops::drop::Drop>::drop",
                "Canon: type inside a function of Rust");
    TEST_ASSERT(canon("app::parse::<impl app::Expr<u8>>::new") == "app::parse::<impl app::Expr<T>>::new", "Canon: type of Rust in another module");
    TEST_ASSERT(canon("View<impl const*>::read() const") == "View<T>::read() const", "Canon: type of C++ with the name impl");
    TEST_ASSERT(canon("<[u8; 16] as app::Read<[u8; 4]>>::read") == "<[u8; N] as app::Read<T>>::read", "Canon: array of Rust");
    std::string deep = "app::A", shortened = "<T>::f"; // 9 levels, of which 8 stay
    for (int level = 0; level < 9; ++level) deep = '<' + deep + ">::f";
    for (int level = 0; level < 8; ++level) shortened = '<' + shortened + ">::f";
    TEST_ASSERT(canon(deep) == shortened, "Canon: nested types of Rust");

    // Test case 3: Only whitespace
    std::string input3 = "   \t\n\r   ";
    std::string expected3 = "";
    TEST_ASSERT(canon(input3) == expected3, "Canon: only whitespace");

    // Test case 4: No special patterns
    std::string input4 = "This is a regular log line.";
    std::string expected4 = "This is a regular log line.";
    TEST_ASSERT(canon(input4) == expected4, "Canon: no special patterns");

    // Test case 5: Empty string
    std::string input5 = "";
    std::string expected5 = "";
    TEST_ASSERT(canon(input5) == expected5, "Canon: empty string");

    // Test case 6: Valgrind line with question marks
    std::string input6 = "??? some error ???";
    std::string expected6 = "??? some error ???"; // Question marks are not canonicalized by canon()
    TEST_ASSERT(canon(input6) == expected6, "Canon: question marks");

    // Test case 7: Valgrind line with 'at :' and 'by :'
    std::string input7 = "   at : main by : func";
    std::string expected7 = "at : main by : func"; // 'at :' and 'by :' are not canonicalized by canon()
    TEST_ASSERT(canon(input7) == expected7, "Canon: at and by");

    TEST_ASSERT(canonicalization::canon(std::string_view("0x")) == "0x", "Incomplete address");
    TEST_ASSERT(canonicalization::canon(std::string_view("f[abi:cxx11](int)")) == "f[abi:cxx11](int)", "ABI tag");
    TEST_ASSERT(canonicalization::canon(std::string_view("int [4]")) == "int []", "Array extent");
    TEST_PASS("canon() function tests completed");
    return true;
}

int main() {
    std::cout << "Running canonicalization tests..." << std::endl;

    bool all_passed = true;

    all_passed &= test_trim_views();
    all_passed &= test_canon_function();

    if (all_passed) {
        std::cout << "\n✅ All canonicalization tests passed!" << std::endl;
        return 0;
    } else {
        std::cout << "\n❌ Some canonicalization tests failed!" << std::endl;
        return 1;
    }
}