#pragma once

#include "ilog_writer.h"
#include "diff_engine.h"
#include <fstream>
#include <string>

class MarkdownLogWriter : public ILogWriter {
public:
    explicit MarkdownLogWriter(const std::string& path);
    ~MarkdownLogWriter() override;

    void writeEntry(const LogEntry& entry) override;
    void writeStats(const LogStats& stats) override;
    void flush() override;
    void writeDiffSummary(const DiffEngine::DiffStats& stats) override;

private:
    void writeHeader();
    void writeTableHeader();
    void writeFooter();
    std::string escape(std::string_view s) const;

    std::ofstream ofs_;
    bool tableStarted_ = false;
    bool footerWritten_ = false;
};
