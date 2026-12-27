#include "file_utils.h"
#include "html_log_writer.h"
#include "log_entry.h"
#include "log_processor.h"
#include "options.h"
#include "test_helpers.h"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <unistd.h> // for unlink

// Helper to create a gzipped file
void createGzipFile(const std::string& path, const std::string& content) {
    std::string cmd = "echo \"" + content + "\" | gzip > " + path;
    int ret = std::system(cmd.c_str());
    (void)ret;
    assert(ret == 0);
}

void testCompression() {
    std::cout << "Testing Compression...\n";
    std::string path = "test_input.log.gz";
    std::string content = "==123== Memcheck, a memory error detector\n==123== ERROR SUMMARY: 0 errors\n";
    createGzipFile(path, content);

    auto stream = openInputFile(path);
    assert(stream != nullptr);

    std::string line;
    std::getline(*stream, line);
    assert(line.find("Memcheck") != std::string::npos); // Verify content reading

    std::cout << "Compression Test Passed\n";
    unlink(path.c_str());
}

void testHtmlOutput() {
    std::cout << "Testing HTML Output...\n";
    std::string path = "test_report.html";
    
    {
        HtmlLogWriter writer(path);
        writer.writeEntry(full_entry());

        LogEntry raw;
        raw.rawContent = "raw only <T&>";
        writer.writeEntry(raw);

        LogEntry lostLeak;
        lostLeak.errorType = "40 bytes in 1 blocks are definitely lost in loss record 1 of 2";
        lostLeak.pid = 1234;
        lostLeak.rawContent = lostLeak.errorType;
        writer.writeEntry(lostLeak);

        LogEntry reachableLeak;
        reachableLeak.errorType = "16 bytes in 1 blocks are still reachable in loss record 2 of 2";
        reachableLeak.pid = 1234;
        reachableLeak.rawContent = reachableLeak.errorType;
        writer.writeEntry(reachableLeak);

        LogEntry conditionalJump;
        conditionalJump.errorType = "Conditional jump or move depends on uninitialised value(s)";
        conditionalJump.pid = 1234;
        conditionalJump.rawContent = conditionalJump.errorType;
        writer.writeEntry(conditionalJump);

        LogEntry doubleFree;
        doubleFree.errorType = "double-free";
        doubleFree.pid = 1234;
        doubleFree.rawContent = "==1234==ERROR: AddressSanitizer: attempting double-free on 0x602000000010 in thread T0:";
        doubleFree.stackTrace.push_back("#0 0x4005 in main main.cpp:12");
        doubleFree.stackFrames.push_back({doubleFree.stackTrace.back(), "0x4005", "main", "main.cpp:12"});
        writer.writeEntry(doubleFree);
        
        LogStats stats;
        stats.linesRead = 100;
        writer.writeStats(stats);
    } // Flush via destructor

    std::ifstream ifs(path);
    assert(ifs.is_open());
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    
    assert(content.find("<html") != std::string::npos);
    const std::string rows = std::regex_replace(content.substr(content.find("<tbody>")), std::regex(" style=\"[^\"]*\""), "");
    const std::string expected =
        "<tbody>\n<tr class=\"error-row\">\n<td><span class=\"badge badge-err\">Error &quot;&lt;T&amp;&gt;</span></td>\n"
        "<td class=\"meta\">PID: 12345<br>TID: 99</td>\n"
        "<td class=\"stack\"><div class=\"context\"><strong>Context:</strong><br>source &lt;T&amp;&gt;<br>"
        "source two &lt;T&amp;&gt;<br></div>stack &lt;T&amp;&gt;\nstack two &lt;T&amp;&gt;\n</td>\n</tr>\n"
        "<tr class=\"error-row\">\n<td><span class=\"badge badge-err\"></span></td>\n"
        "<td class=\"meta\">PID: 0<br>TID: -</td>\n<td class=\"stack\">raw only &lt;T&amp;&gt;</td>\n</tr>\n";
    assert(expect_text("HTML rows", rows.substr(0, expected.size()), expected));
    assert(content.find("badge-err") != std::string::npos);
    assert(content.find("<tr class=\"leak-row\">\n<td><span class=\"badge badge-leak\">40 bytes in 1 blocks are definitely lost") != std::string::npos);
    assert(content.find("<tr class=\"leak-row\">\n<td><span class=\"badge badge-leak\">16 bytes in 1 blocks are still reachable") != std::string::npos);
    assert(content.find("<tr class=\"error-row\">\n<td><span class=\"badge badge-err\">Conditional jump or move depends") != std::string::npos);
    assert(content.find("<tr class=\"error-row\">\n<td><span class=\"badge badge-err\">double-free<") != std::string::npos);

    std::cout << "HTML Output Test Passed\n";
    unlink(path.c_str());

    std::string diffPath = "test_diff_report.html";
    {
        HtmlLogWriter writer(diffPath);
        DiffEngine::DiffStats diffStats{1, 1, 0, 100.0, 100.0};
        writer.writeDiffSummary(diffStats);

        LogEntry entry;
        entry.errorType = "Invalid write of size 4";
        entry.pid = 42;
        entry.rawContent = "Invalid write of size 4";
        writer.writeEntry(entry);
    }
    std::ifstream diffIfs(diffPath);
    assert(diffIfs.is_open());
    std::string diffContent((std::istreambuf_iterator<char>(diffIfs)), std::istreambuf_iterator<char>());
    auto summaryPos = diffContent.find("Diff Summary");
    auto tbodyPos = diffContent.find("<tbody>");
    auto entryPos = diffContent.find("Invalid write of size 4");
    auto closePos = diffContent.find("</tbody></table>");
    assert(summaryPos != std::string::npos);
    assert(tbodyPos != std::string::npos);
    assert(entryPos != std::string::npos);
    assert(closePos != std::string::npos);
    assert(summaryPos < tbodyPos);
    assert(tbodyPos < entryPos);
    assert(entryPos < closePos);
    unlink(diffPath.c_str());

    std::string emptyPath = "test_empty_report.html";
    {
        HtmlLogWriter writer(emptyPath);
        LogStats stats;
        stats.linesRead = 5;
        writer.writeStats(stats);
    }
    std::ifstream emptyIfs(emptyPath);
    assert(emptyIfs.is_open());
    std::string emptyContent((std::istreambuf_iterator<char>(emptyIfs)), std::istreambuf_iterator<char>());
    assert(emptyContent.find("<tbody>") != std::string::npos);
    assert(emptyContent.find("</tbody></table>") != std::string::npos);
    unlink(emptyPath.c_str());
}

int main() {
    try {
        testCompression();
        testHtmlOutput();
    } catch (const std::exception& e) {
        std::cerr << "Test Failed: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
