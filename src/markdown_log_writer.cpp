#include "markdown_log_writer.h"
#include "file_utils.h"
#include "log_processor.h" // For LogStats if needed
#include <iomanip>
#include <stdexcept>

MarkdownLogWriter::MarkdownLogWriter(const std::string& path) : ofs_(path) {
    if (!ofs_) {
        throw std::runtime_error("Failed to open Markdown report file: " + path);
    }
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
    if (tableStarted_ || !ofs_.is_open()) return;
    ofs_ << "\n| Type | PID:TID | Details |\n";
    ofs_ << "|---|---|---|\n";
    tableStarted_ = true;
}

void MarkdownLogWriter::writeFooter() {
    if (footerWritten_ || !ofs_.is_open()) return;
    writeTableHeader();
    footerWritten_ = true;
}

void MarkdownLogWriter::writeEntry(const LogEntry& entry) {
    if (!ofs_.is_open()) return;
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

void MarkdownLogWriter::writeRaw(const std::string&) {}

void MarkdownLogWriter::writeStats(const LogStats& stats) {
    if (footerWritten_ || !ofs_.is_open()) return;
    writeTableHeader();

    // Add stats summary section
    ofs_ << "\n## Statistics\n\n";
    ofs_ << "- **Lines Processed**: " << stats.linesRead << "\n";
    ofs_ << "- **Blocks Found**: " << stats.blocksFound << "\n";
    ofs_ << "- **Unique Errors**: " << stats.uniqueBlocks << "\n";
    
    footerWritten_ = true;
}

void MarkdownLogWriter::setUseColor(bool /*enable*/) { /* No-op */ }
void MarkdownLogWriter::writeStatsJson(const LogStats& /*stats*/, const std::string& /*path*/) const { /* No-op */ }

void MarkdownLogWriter::flush() {
    if (ofs_.is_open()) ofs_.flush();
}

void MarkdownLogWriter::writeDiffSummary(const DiffEngine::DiffStats& stats) {
    if (!ofs_.is_open()) return;
    
    ofs_ << "\n## Diff Summary\n\n";
    ofs_ << "| Category | Count | Rate |\n";
    ofs_ << "|---|---|---|\n";
    ofs_ << "| New Errors | " << stats.totalNew << " | " << std::fixed << std::setprecision(1) << stats.regressionRate << "% |\n";
    ofs_ << "| Fixed Errors | " << stats.totalFixed << " | " << stats.fixRate << "% |\n";
    ofs_ << "| Common Errors | " << stats.totalCommon << " | - |\n";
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
