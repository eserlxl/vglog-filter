#include "../include/log_processor.h"
#include "../include/options.h"
#include "../include/log_writer.h"
#include "test_helpers.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/stat.h>

// Mock Writer to capture output
class CapturingWriter : public ILogWriter {
public:
    std::vector<LogEntry> entries;
    void writeEntry(const LogEntry& entry) override {
        entries.push_back(entry);
    }
    void writeStats(const LogStats&) override {}
    void writeStatsJson(const LogStats&, const std::string&) const override {}
    void writeRaw(const std::string&) override {}
    void setUseColor(bool) override {}
    void flush() override {}
    void writeDiffSummary(const DiffEngine::DiffStats&) override {}
};

void test_context_loading() {
    // Create a dummy source file
    std::string srcFile = "dummy_source.c";
    std::ofstream ofs(srcFile);
    ofs << "int main() {\n";
    ofs << "  int* p = 0;\n";
    ofs << "  return *p;\n"; // Line 3
    ofs << "}\n";
    ofs.close();

    std::string absPath = std::filesystem::absolute(srcFile).string();

    Options opt;
    opt.contextLines = 1;
    opt.jobs = 2; // Force parallel
    // Need sanitized parser or auto
    opt.sanitizerType = SanitizerType::Valgrind;

    auto writer = std::make_unique<CapturingWriter>();
    auto* wPtr = writer.get();
    LogProcessor processor(opt, std::move(writer));

    // One line above and one below the place, as far as the file has them
    const std::pair<int, std::vector<std::string>> cases[] = {
        {1, {"int main() {", "  int* p = 0;"}},
        {3, {"  int* p = 0;", "  return *p;", "}"}},
        {4, {"  return *p;", "}"}},
    };
    for (const auto& [place, expected] : cases) {
        std::stringstream input;
        input << "==123== Invalid read of size 4\n";
        input << "==123==    at 0x400: main (" << absPath << ":" << place << ")\n";
        input << "==123==\n";
        wPtr->entries.clear();
        processor.processStream(input);
        assert(wPtr->entries.size() == 1);
        const auto& actual = wPtr->entries[0].sourceContext;
        if (actual != expected) {
            std::cerr << "FAIL: Context for line " << place << ": got [";
            for (const auto& line : actual) std::cerr << "\"" << line << "\", ";
            std::cerr << "]\n";
            std::exit(1);
        }
    }

    std::filesystem::remove(srcFile);
    std::cout << "test_context_loading passed\n";
}

void test_context_loading_outside() {
    // A link inside the current folder leads out of it, a pipe would never answer.
    const std::string link = "context_outside.c";
    const std::string pipe = "context_pipe.c";
    std::filesystem::remove(link);
    std::filesystem::remove(pipe);
    std::filesystem::create_symlink("/etc/passwd", link);
    assert(mkfifo(pipe.c_str(), 0600) == 0);

    SourceLoader loader;
    const bool empty = loader.loadContext(link, 1, 1).empty() &&
                       loader.loadContext("/etc/passwd", 1, 1).empty() &&
                       loader.loadContext("../../../../../../../../etc/passwd", 1, 1).empty() &&
                       loader.loadContext(pipe, 1, 1).empty();
    std::filesystem::remove(link);
    std::filesystem::remove(pipe);
    assert(empty);
    std::cout << "test_context_loading_outside passed\n";
}

int main() {
    test_context_loading();
    test_context_loading_outside();
    return 0;
}
