#include "../include/markdown_log_writer.h"
#include "../include/log_entry.h"
#include "../include/log_processor.h" // For LogStats
#include "test_helpers.h"
#include <cassert>
#include <filesystem>
#include <iostream>
#include <string>

void test_markdown_creation() {
    std::string path = "test_output.md";
    {
        MarkdownLogWriter writer(path);
        // Empty table is written on footer when no entries arrive
    }
    
    std::string content = read_file_to_string(path);
    assert(content.find("# Valgrind Analysis Report") != std::string::npos);
    // The second column carries PID (and optional TID), not a search field.
    assert(content.find("| Type | PID:TID | Details |") != std::string::npos);
    std::filesystem::remove(path);
    std::cout << "test_markdown_creation passed\n";
}

void test_markdown_entry() {
    std::string path = "test_entry.md";
    {
        MarkdownLogWriter writer(path);
        LogEntry entry;
        entry.errorType = "InvalidRead & Write";
        entry.pid = 12345;
        entry.tid = 2;
        entry.rawContent = "Raw Content";
        entry.sourceContext.push_back("a & b < c | d");
        entry.stackTrace.push_back("main (main.cpp:10)");
        entry.stackTrace.push_back("helper (main.cpp:20)");
        
        writer.writeEntry(entry);
        writer.writeEntry(entry);
    } // Flush destructor
    
    std::string content = read_file_to_string(path);
    assert(content == "# Valgrind Analysis Report\n\n| Type | PID:TID | Details |\n|---|---|---|\n"
        "| **InvalidRead &amp; Write** | 12345:2 | <details><summary>Stack Trace</summary><br><pre>--- Source Context ---<br>a &amp; b &lt; c &#124; d<br>main (main.cpp:10)<br>helper (main.cpp:20)</pre></details> |\n"
        "| **InvalidRead &amp; Write** | 12345:2 | <details><summary>Stack Trace</summary><br><pre>--- Source Context ---<br>a &amp; b &lt; c &#124; d<br>main (main.cpp:10)<br>helper (main.cpp:20)</pre></details> |\n");
    assert(content.find("| 12345:2 |") != std::string::npos);
    assert(content.find("<details>") != std::string::npos);
    assert(content.find("--- Source Context ---<br>a &amp; b &lt; c &#124; d<br>main (main.cpp:10)<br>helper (main.cpp:20)") != std::string::npos);
    assert(content.find("\\n") == std::string::npos);
    
    std::filesystem::remove(path);
    std::cout << "test_markdown_entry passed\n";
}

void test_markdown_diff_summary() {
    std::string path = "test_diff.md";
    {
        MarkdownLogWriter writer(path);
        DiffEngine::DiffStats stats;
        stats.totalNew = 5;
        stats.totalFixed = 2;
        stats.totalCommon = 10;
        stats.regressionRate = 10.5;
        stats.fixRate = 5.0;
        
        writer.writeDiffSummary(stats);
    }
    
    std::string content = read_file_to_string(path);
    auto summaryPos = content.find("## Diff Summary");
    auto tablePos = content.find("\n\n| Type | PID:TID | Details |\n|---|---|---|\n");
    assert(summaryPos != std::string::npos);
    assert(tablePos != std::string::npos);
    assert(summaryPos < tablePos);
    assert(content.find("| New Errors | 5 | 10.5% |") != std::string::npos);
    assert(content.find("| Common Errors | 10 | - |") != std::string::npos);
    assert(content.find("| Fixed Errors | 2 | 5.000000% |") == std::string::npos);
    assert(content.find("| Fixed Errors | 2 | 5.0% |") != std::string::npos);

    std::filesystem::remove(path);

    std::string withEntriesPath = "test_diff_entries.md";
    {
        MarkdownLogWriter writer(withEntriesPath);
        DiffEngine::DiffStats stats{1, 0, 0, 0.0, 0.0};
        writer.writeDiffSummary(stats);

        LogEntry entry;
        entry.errorType = "Invalid write of size 4";
        entry.pid = 77;
        entry.stackTrace.push_back("at 0x1: g (f.c:2)");
        writer.writeEntry(entry);
    }

    std::string withEntries = read_file_to_string(withEntriesPath);
    auto diffPos = withEntries.find("## Diff Summary");
    auto headPos = withEntries.find("\n\n| Type | PID:TID | Details |\n|---|---|---|\n");
    auto entryPos = withEntries.find("**Invalid write of size 4**");
    assert(diffPos != std::string::npos);
    assert(headPos != std::string::npos);
    assert(entryPos != std::string::npos);
    assert(diffPos < headPos);
    assert(headPos < entryPos);
    assert(withEntries.find("\\n") == std::string::npos);

    std::filesystem::remove(withEntriesPath);

    std::string emptyStatsPath = "test_empty_stats.md";
    {
        MarkdownLogWriter writer(emptyStatsPath);
        LogStats stats;
        stats.linesRead = 10;
        writer.writeStats(stats);
    }
    std::string emptyStats = read_file_to_string(emptyStatsPath);
    auto emptyHeadPos = emptyStats.find("| Type | PID:TID | Details |");
    auto statsPos = emptyStats.find("## Statistics");
    assert(emptyHeadPos != std::string::npos);
    assert(statsPos != std::string::npos);
    assert(emptyHeadPos < statsPos);

    std::filesystem::remove(emptyStatsPath);
    std::cout << "test_markdown_diff_summary passed\n";
}

int main() {
    test_markdown_creation();
    test_markdown_entry();
    test_markdown_diff_summary();
    return 0;
}
