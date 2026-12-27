// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "test_helpers.h"
#include "diff_engine.h"
#include <sstream>

bool test_diff_json_export() {
    LogEntry e1;
    e1.errorType = "Leak";
    e1.pid = 100;
    e1.signature = "sig1";
    
    LogEntry e2;
    e2.errorType = "InvalidRead";
    e2.pid = 101;
    e2.signature = "sig2";
    e2.stackFrames.push_back({"", "0x1", "f(\"x\")", "a.c:3"});
    
    std::vector<LogEntry> baseline = {e1};
    std::vector<LogEntry> target = {e2}; // e1 fixed (missing in target), e2 new (missing in baseline)
    
    auto result = DiffEngine::compare(baseline, target);
    auto stats = DiffEngine::computeStats(result);
    
    stats.regressionRate = 100.0 / 3;
    
    std::stringstream ss;
    DiffEngine::writeDiffJson(result, stats, ss);
    
    std::string json = ss.str();
    
    TEST_ASSERT(json.contains("\"regressionRate\": 33.3333,\n"), "A rate keeps its fraction");
    TEST_ASSERT(json.find("\"totalNew\": 1") != std::string::npos, "Stats New missing");
    TEST_ASSERT(json.find("\"totalFixed\": 1") != std::string::npos, "Stats Fixed missing");
    
    TEST_ASSERT(json.find("\"newErrors\": [") != std::string::npos, "New Errors array missing");
    TEST_ASSERT(json.find("\"type\": \"InvalidRead\",\n      \"pid\": 101,\n      \"function\": \"f(\\\"x\\\")\",\n"
                          "      \"location\": \"a.c:3\",\n      \"signature\": \"sig2\"\n") != std::string::npos,
                "New error missing");
    
    TEST_ASSERT(json.find("\"fixedErrors\": [") != std::string::npos, "Fixed Errors array missing");
    TEST_ASSERT(json.find("\"type\": \"Leak\",\n      \"pid\": 100,\n      \"signature\": \"sig1\"\n") !=
                    std::string::npos,
                "Fixed error missing");
    
    TEST_PASS("Diff JSON Export works");
    return true;
}

int main() {
    if (test_diff_json_export()) {
        std::cout << "All diff tests passed\n";
        return 0;
    }
    return 1;
}
