#include "markdown_log_writer.h"
#include "file_utils.h"
#include <iomanip>

MarkdownLogWriter::MarkdownLogWriter(const std::string& path) : file_(openOutputFile(path)) {
    writeHeader();
}

MarkdownLogWriter::~MarkdownLogWriter() {
    writeFooter();
    flushOutput(ofs_);
}

void MarkdownLogWriter::writeHeader() {
    ofs_ << "# Valgrind Analysis Report\n";
}

void MarkdownLogWriter::writeTableHeader() {
    if (tableStarted_) return;
    ofs_ << "\n| Type | PID:TID | Details |\n";
    ofs_ << "|---|---|---|\n";
    tableStarted_ = true;
}

void MarkdownLogWriter::writeFooter() {
    if (footerWritten_) return;
    writeTableHeader();
    footerWritten_ = true;
}

void MarkdownLogWriter::writeEntry(const LogEntry& entry) {
    writeTableHeader();

    // Use <details> for stack trace to keep table clean
    std::string type = escape(entry.errorType);
    std::string pid = std::to_string(entry.pid) + (entry.tid ? ":" + std::to_string(*entry.tid) : "");
    
    ofs_ << "| **" << type << "** | " << pid << " | ";
    
    // Stack trace in details
    ofs_ << "<details><summary>Stack Trace</summary><br><pre>";
    bool firstLine = true;
    auto writeLine = [&](std::string_view line) {
        if (!firstLine) ofs_ << "<br>";
        ofs_ << escape(line);
        firstLine = false;
    };
    if (!entry.sourceContext.empty()) {
        writeLine("--- Source Context ---");
        for (const auto& line : entry.sourceContext) {
            writeLine(line);
        }
    }
    for (const auto& line : entry.stackTrace) {
        writeLine(line);
    }
    ofs_ << "</pre></details> |\n";
}

void MarkdownLogWriter::writeStats(const LogStats& stats) {
    if (footerWritten_) return;
    writeTableHeader();

    // Add stats summary section
    ofs_ << "\n## Statistics\n\n";
    ofs_ << "- **Lines Processed**: " << stats.linesRead << "\n";
    ofs_ << "- **Blocks Found**: " << stats.blocksFound << "\n";
    ofs_ << "- **Unique Errors**: " << stats.uniqueBlocks << "\n";
    ofs_ << "- **Filtered Out**: " << stats.filteredCount << "\n";
    
    footerWritten_ = true;
}

void MarkdownLogWriter::writeDiffSummary(const DiffEngine::DiffStats& stats) {
    
    ofs_ << "\n## Diff Summary\n\n";
    ofs_ << "| Category | Count | Rate |\n";
    ofs_ << "|---|---|---|\n";
    ofs_ << "| New Errors | " << stats.totalNew << " | " << std::fixed << std::setprecision(1) << stats.regressionRate << "% |\n";
    ofs_ << "| Fixed Errors | " << stats.totalFixed << " | " << stats.fixRate << "% |\n";
    ofs_ << "| Common Errors | " << stats.totalCommon << " | - |\n";
}

void MarkdownLogWriter::writeHeading(const char* title) {
    ofs_ << "\n## " << title << "\n";
    tableStarted_ = false;
}

std::string MarkdownLogWriter::escape(std::string_view s) const {
    std::string res;
    res.reserve(s.size());
    for (char c : s) {
        if (c == '&') res += "&amp;";
        else if (c == '|') res += "&#124;"; // HTML entity for pipe
        else if (c == '<') res += "&lt;";
        else if (c == '>') res += "&gt;";
        else if (c == '\\') res += "&#92;";
        else if (c == '`') res += "&#96;";
        else if (c == '*') res += "&#42;";
        else if (c == '_') res += "&#95;";
        else if (c == '[') res += "&#91;";
        else if (c == ']') res += "&#93;";
        else if (c == '~') res += "&#126;";
        else if (c == '\n') res += "<br>";
        else if (c == '\r') {} // Ignore
        else res += c;
    }
    return res;
}
