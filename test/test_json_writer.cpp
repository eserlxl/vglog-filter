#include "json/simple_json_builder.h"
#include "../include/log_writer.h"
#include "../include/options.h"
#include "../include/log_entry.h"
#include "test_helpers.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

// Verify JSON array output
void test_json_array_empty() {
    std::string path = "test_array_empty.json";
    Options opt;
    opt.jsonOutput = true;
    opt.jsonArray = true;
    opt.outputFile = path;
    
    {
        LogWriter writer(opt);
        // No entries
    }
    
    std::string content = read_file_to_string(path);
    assert(content == "[]"); // Should be empty array
    
    std::filesystem::remove(path);
    std::cout << "test_json_array_empty passed\n";
}

void test_json_array_content() {
    std::string path = "test_array_content.json";
    Options opt;
    opt.jsonOutput = true;
    opt.jsonArray = true;
    opt.outputFile = path;
    
    {
        LogWriter writer(opt);
        LogEntry e1;
        e1.rawContent = "Entry1\xe9";
        e1.signature = "sig1";
        writer.writeEntry(e1);
        
        LogEntry e2;
        e2.rawContent = "Entry2";
        e2.signature = "sig2";
        writer.writeEntry(e2);
    }
    
    std::string content = read_file_to_string(path);
    
    // Check format: [ {...}, {...} ]
    assert(content.starts_with("["));
    assert(content.ends_with("]"));
    assert(content.find(R"("raw":"Entry1\ufffd")") != std::string::npos);
    assert(content.find("\"raw\":\"Entry2\"") != std::string::npos);
    // Check for comma
    assert(content.find("},{") != std::string::npos || content.find("}, {") != std::string::npos);
    
    std::filesystem::remove(path);
    std::cout << "test_json_array_content passed\n";
}

void test_json_escaped_keys() {
    const auto key = "a\"\\";
    assert(json::Builder().add(key, "text").str() == R"({"a\"\\":"text"})");
    assert(json::Builder().add(key, 1).str() == R"({"a\"\\":1})");
    assert(json::Builder().add(key, true).str() == R"({"a\"\\":true})");
    assert(json::Builder().startObject(key).endObject().str() == R"({"a\"\\":{}})");
    assert(json::Builder().startArray(key).endArray().str() == R"({"a\"\\":[]})");
    std::cout << "test_json_escaped_keys passed\n";
}

void test_json_utf8_values() {
    assert(json_utils::escape_string("\xed\x9f\xbf") == "\xed\x9f\xbf");
    assert(json_utils::escape_string("\b\f") == R"(\b\f)");
    const auto valid = "\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80";
    assert(json_utils::escape_string(valid) == valid);
    assert(json_utils::escape_string("\xc0\xaf") == R"(\ufffd\ufffd)");
    assert(json_utils::escape_string("\xe0\x80\x80") == R"(\ufffd\ufffd\ufffd)");
    assert(json_utils::escape_string("\xed\xa0\x80") == R"(\ufffd\ufffd\ufffd)");
    assert(json_utils::escape_string("\xf4\x90\x80\x80") == R"(\ufffd\ufffd\ufffd\ufffd)");
    assert(json_utils::escape_string("\xe2\x82") == R"(\ufffd\ufffd)");
    assert(json_utils::escape_string("\xe2\xc3\xa9") == "\\ufffd\xc3\xa9");
    std::cout << "test_json_utf8_values passed\n";
}

int main() {
    test_json_array_empty();
    test_json_array_content();
    test_json_escaped_keys();
    test_json_utf8_values();
    return 0;
}
