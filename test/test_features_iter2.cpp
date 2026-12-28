// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "html_log_writer.h"
#include "diff_engine.h"
#include "log_entry.h"
#include "test_helpers.h"
#include <iostream>
#include <filesystem>
#include <fstream>
#include <vector>
#include <cassert>

bool testLogEntryEquality() {
    std::cout << "Testing LogEntry Equality...\n";
    LogEntry e1; e1.signature = "abc"; e1.errorType = "TypeA";
    LogEntry e2; e2.signature = "abc"; e2.errorType = "TypeA";
    LogEntry e3; e3.signature = "def"; e3.errorType = "TypeA";

    if (!(e1 == e2)) {
        std::cerr << "FAIL: e1 should equal e2\n";
        return false;
    }
    if (e1 == e3) {
        std::cerr << "FAIL: e1 should not equal e3\n";
        return false;
    }
    std::cout << "PASS: LogEntry Equality\n";
    return true;
}

bool testHtmlDiffSummary() {
    std::cout << "Testing HtmlLogWriter Diff Summary...\n";
    const std::string path = "test_html_diff.html";
    {
        HtmlLogWriter writer(path);
        writer.writeDiffSummary({std::vector<LogEntry>(1), {}, 3});
    }
    
    std::string content = read_file_to_string(path);
    
    if (content.find("Diff Summary") == std::string::npos) return false;
    if (content.find("New Errors") == std::string::npos) return false;
    if (content.find("33.3%") == std::string::npos) return false;

    std::filesystem::remove(path);
    std::cout << "PASS: HtmlLogWriter Diff Summary\n";
    return true;
}

int main() {
    bool pass = true;
    pass &= testLogEntryEquality();
    pass &= testHtmlDiffSummary();
    return pass ? 0 : 1;
}
