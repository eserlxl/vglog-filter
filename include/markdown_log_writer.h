#pragma once

#include "ilog_writer.h"
#include "diff_engine.h"
#include "file_utils.h"
#include <ostream>
#include <string>

class MarkdownLogWriter : public ILogWriter {
public:
    explicit MarkdownLogWriter(const std::string& path);

    void writeEntry(const LogEntry& entry) override;
    void writeStats(const LogStats& stats) override;
    void writeDiffSummary(const DiffEngine::DiffStats& stats) override;
    void writeHeading(const char* title) override;

private:
    void writeTableHeader();
    std::string escape(std::string_view s) const;

    OutputFile file_;
    std::ostream& ofs_ = *file_;
    bool tableStarted_ = false;
};
