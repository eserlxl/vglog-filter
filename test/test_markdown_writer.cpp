#include "../include/markdown_log_writer.h"
#include "../include/log_entry.h"
#include "../include/log_stats.h"
#include "test_helpers.h"
#include <cassert>
#include <filesystem>
#include <iostream>
#include <string>

void test_markdown_entry() {
    std::string path = "test_entry.md";
    {
        MarkdownLogWriter writer(path);
        LogEntry entry;
        entry.errorType = "InvalidRead & Write";
        entry.pid = 12345;
        entry.tid = 2;
        entry.timestamp = "00:00:00:01.300";
        entry.rawContent = "Raw Content";
        entry.sourceContext.push_back("a & b < c | d");
        entry.stackTrace.push_back("main (main.cpp:10)");
        entry.stackTrace.push_back("helper (main.cpp:20)");
        entry.stackFrames = {{"main (main.cpp:10)", "", "main", "main.cpp:10"}, {"helper (main.cpp:20)", "", "helper", "main.cpp:20"}};
        
        writer.writeEntry(entry);
        writer.writeEntry(entry);
        LogEntry withoutStack;
        withoutStack.errorType = "SEGV";
        withoutStack.pid = 7;
        withoutStack.rawContent = "==7==ERROR: x\n==7==Hint\n";
        writer.writeEntry(withoutStack);
        withoutStack.stackTrace.push_back("Address 0x0 is not stack'd"); // a note alone does not replace the headline
        writer.writeEntry(withoutStack);
    } // Flush destructor
    
    std::string content = read_file_to_string(path);
    assert(content == "# vglog-filter report\n\n| Type | PID:TID | Details |\n|---|---|---|\n"
        "| <code>InvalidRead &amp; Write</code> | 12345:2<br>00:00:00:01.300 | <details><summary>Stack Trace</summary><br><pre>--- Source Context ---<br>&gt; a &amp; b &lt; c &#124; d<br>main (main.cpp:10)<br>helper (main.cpp:20)</pre></details> |\n"
        "| <code>InvalidRead &amp; Write</code> | 12345:2<br>00:00:00:01.300 | <details><summary>Stack Trace</summary><br><pre>--- Source Context ---<br>&gt; a &amp; b &lt; c &#124; d<br>main (main.cpp:10)<br>helper (main.cpp:20)</pre></details> |\n"
        "| <code>SEGV</code> | 7 | <details><summary>Stack Trace</summary><br><pre>==7==ERROR: x<br>==7==Hint<br></pre></details> |\n"
        "| <code>SEGV</code> | 7 | <details><summary>Stack Trace</summary><br><pre>==7==ERROR: x<br>==7==Hint<br></pre></details> |\n");
    
    {
        MarkdownLogWriter writer(path);
        writer.writeStats({});
    }
    assert(read_file_to_string(path).starts_with(
        "# vglog-filter report\n\n| Type | PID:TID | Details |\n|---|---|---|\n\n## Statistics\n"));

    std::filesystem::remove(path);
    std::cout << "test_markdown_entry passed\n";
}

int main() {
    test_markdown_entry();
    return 0;
}
