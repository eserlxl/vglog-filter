#pragma once

#include "ilog_writer.h"
#include "diff_engine.h"
#include <memory>
#include <ostream>
#include <string>

class MarkdownLogWriter : public ILogWriter {
public:
    explicit MarkdownLogWriter(const std::string& path);
    ~MarkdownLogWriter() override;

    void writeEntry(const LogEntry& entry) override;
    void writeStats(const LogStats& stats) override;
    void writeDiffSummary(const DiffEngine::DiffStats& stats) override;
    void writeHeading(const char* title) override;

private:
    void writeHeader();
    void writeTableHeader();
    void writeFooter();
    std::string escape(std::string_view s) const;

    std::unique_ptr<std::ostream> file_;
    std::ostream& ofs_ = *file_;
    bool tableStarted_ = false;
    bool footerWritten_ = false;
};
