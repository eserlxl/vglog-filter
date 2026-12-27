// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "test_helpers.h"
#include "csv_log_writer.h"
#include "yaml_log_writer.h"
#include "file_utils.h"
#include "log_entry.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <unistd.h>

bool test_csv_output() {
    const std::string path = "test_writers_iter1_csv.csv";
    {
        CsvLogWriter writer(path);
        LogEntry entry = full_entry();
        entry.stackFrames[0].location = "main,1.cpp:55";
        writer.writeEntry(entry);
    }
    const std::string content = read_file_to_string(path);
    std::remove(path.c_str());
    const std::string expected = "Timestamp,PID,TID,ErrorType,SourceFile,Line,Function,Signature\n"
        "12:34:56,12345,99,\"Error \"\"<T&>\",\"main,1.cpp\",55,\"func, <T&>\",\"sig one\nsig two\"\n";
    return expect_text("CSV record", content, expected);
}

bool test_yaml_output() {
    const std::string path = "test_writers_iter1_yaml.yaml";
    { YamlLogWriter withoutErrors(path); }
    TEST_ASSERT(expect_text("YAML without errors", read_file_to_string(path), "[]\n"), "An empty list");
    {
        YamlLogWriter writer(path);
        LogEntry entry = full_entry();
        entry.timestamp = "01:02:03:04.567";
        writer.writeEntry(entry);
        entry.timestamp.reset();
        writer.writeEntry(entry);
    }
    const std::string content = read_file_to_string(path);
    std::remove(path.c_str());
    const std::string type = "- type: \"Error \\\"<T&>\"\n";
    const std::string rest = "  pid: 12345\n  tid: 99\n"
        "  stack:\n    - function: \"func, <T&>\"\n      location: \"main.cpp:55\"\n"
        "    - function: \"other\"\n      location: \"other.cpp:7\"\n"
        "  signature: \"sig one\\nsig two\"\n";
    return expect_text("YAML records", content, type + "  timestamp: \"01:02:03:04.567\"\n" + rest + type + rest);
}

bool test_gzip_output() {
    std::string path = "test_writers_iter1_gzip.txt.gz";
    {
        auto out = openOutputFile(path);
        *out << "Hello Gzip";
    }
    
    TEST_ASSERT(std::filesystem::exists(path), "Gzip file should exist");
    
    auto in = openInputFile(path);
    std::stringstream buffer;
    buffer << in->rdbuf();
    std::string content = buffer.str();
    
    std::remove(path.c_str());
    
    TEST_ASSERT(content == "Hello Gzip", "Gzip content mismatch");
    TEST_PASS("Gzip Output works");
    return true;
}

// A quote in the name must reach the shell as part of the name, and content larger than the
// stream buffer must survive.
bool test_compressed_round_trip(const std::string& extension) {
    const std::filesystem::path dir = "vglog_it's_" + std::to_string(getpid());
    std::filesystem::create_directory(dir);
    const std::string path = (dir / ("log" + extension)).string();
    std::string expected;
    for (int i = 0; i < 5000; ++i) expected += "line " + std::to_string(i) + "\n";
    {
        auto out = openOutputFile(path);
        for (char c : expected) out->put(c);
    }
    std::stringstream buffer;
    buffer << openInputFile(path)->rdbuf();
    std::filesystem::remove_all(dir);

    TEST_ASSERT(buffer.str() == expected, "Round trip mismatch for " + extension);
    TEST_PASS("Round trip works for " + extension);
    return true;
}

bool test_failed_compression_is_reported() {
    const std::string path = "vglog_cut_" + std::to_string(getpid()) + ".gz";
    { *openOutputFile(path) << std::string(3000, 'x') << "\nend\n"; }
    TEST_ASSERT(!outputFailed(), "A good output was reported as failed");
    std::filesystem::resize_file(path, 20);
    std::string line;
    auto cut = openInputFile(path);
    while (std::getline(*cut, line)) {}
    std::filesystem::remove(path);
    TEST_ASSERT(cut->bad(), "A damaged file must not look like a normal end");

    auto missing = openInputFile(path);
    while (std::getline(*missing, line)) {}
    TEST_ASSERT(missing->bad(), "A missing file must not look empty");

    bool thrown = false;
    try { (void)openOutputFile("/nonexistent/out.csv.gz"); } catch (const std::runtime_error&) { thrown = true; }
    TEST_ASSERT(thrown, "An output that cannot be created must be an error");

    const std::string oldPath = std::getenv("PATH") ? std::getenv("PATH") : "";
    setenv("PATH", "/nonexistent", 1);
    { *openOutputFile(path); }
    setenv("PATH", oldPath.c_str(), 1);
    std::filesystem::remove(path);
    TEST_ASSERT(outputFailed(), "A missing gzip program must be reported");
    TEST_PASS("Failed compression is reported");
    return true;
}

int main() {
    bool all = true;
    all &= test_csv_output();
    all &= test_yaml_output();
    all &= test_gzip_output();
    all &= test_compressed_round_trip(".gz");
    if (std::system("command -v zstd > /dev/null") == 0)
        all &= test_compressed_round_trip(".zst");
    else
        std::cout << "SKIP: zstd is not installed\n";
    all &= test_failed_compression_is_reported(); // last: it sets the failure flag
    if (all) std::cout << "All writer tests passed\n";
    return all ? 0 : 1;
}
