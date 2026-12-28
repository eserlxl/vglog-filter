#include "html_log_writer.h"
#include "log_entry.h"
#include "log_processor.h"
#include "options.h"
#include "parsers/asan_parser.h"
#include "test_helpers.h"

#include <cassert>
#include <iostream>
#include <string>
#include <unistd.h> // for unlink

void testHtmlOutput() {
    std::cout << "Testing HTML Output...\n";
    std::string path = "test_report.html";
    
    {
        HtmlLogWriter writer(path);
        writer.writeEntry(full_entry());

        LogEntry raw;
        raw.rawContent = "raw only <T&> main::'lambda'()";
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

        writer.writeEntry(parsers::AsanParser().parseBlock(
            "==1234==ERROR: AddressSanitizer: attempting double-free on 0x602000000010 in thread T0:\n"
            "    #0 0x4005 in main main.cpp:12\n"));
        
        LogStats stats;
        stats.linesRead = 100;
        writer.writeStats(stats);
    } // Flush via destructor

    std::string content = read_file_to_string(path);
    
    assert(content.find("<meta charset=\"UTF-8\">") != std::string::npos);
    const std::string rows = std::regex_replace(content.substr(content.find("<tbody>")), std::regex(" style=\"[^\"]*\""), "");
    const std::string expected =
        "<tbody>\n<tr class=\"error-row\">\n<td><span class=\"badge badge-err\">Error &quot;&lt;T&amp;&gt;</span></td>\n"
        "<td class=\"meta\">PID: 12345<br>TID: 99<br>12:34:56</td>\n"
        "<td class=\"stack\"><div class=\"context\"><strong>Context:</strong><br>&gt; source &lt;T&amp;&gt;<br>"
        "  source two &lt;T&amp;&gt;<br></div>stack &lt;T&amp;&gt;\nstack two &lt;T&amp;&gt;</td>\n</tr>\n"
        "<tr class=\"error-row\">\n<td><span class=\"badge badge-err\"></span></td>\n"
        "<td class=\"meta\">PID: -<br>TID: -</td>\n<td class=\"stack\">raw only &lt;T&amp;&gt; main::&#39;lambda&#39;()</td>\n</tr>\n";
    assert(expect_text("HTML rows", rows.substr(0, expected.size()), expected));
    assert(content.find("<tr class=\"leak-row\">\n<td><span class=\"badge badge-leak\">40 bytes in 1 blocks are definitely lost") != std::string::npos);
    assert(content.find("<tr class=\"leak-row\">\n<td><span class=\"badge badge-leak\">16 bytes in 1 blocks are still reachable") != std::string::npos);
    assert(content.find("<tr class=\"error-row\">\n<td><span class=\"badge badge-err\">Conditional jump or move depends") != std::string::npos);
    assert(content.find("<tr class=\"error-row\">\n<td><span class=\"badge badge-err\">double-free<") != std::string::npos);
    assert(content.contains("<td class=\"stack\">==1234==ERROR: AddressSanitizer: attempting double-free on"));

    std::cout << "HTML Output Test Passed\n";
    unlink(path.c_str());

    std::string emptyPath = "test_empty_report.html";
    {
        HtmlLogWriter writer(emptyPath);
        LogStats stats;
        stats.linesRead = 5;
        writer.writeStats(stats);
    }
    std::string emptyContent = read_file_to_string(emptyPath);
    assert(emptyContent.find("<tbody>") != std::string::npos);
    assert(emptyContent.find("</tbody></table>") != std::string::npos);
    unlink(emptyPath.c_str());
}

int main() {
    try {
        testHtmlOutput();
    } catch (const std::exception& e) {
        std::cerr << "Test Failed: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
