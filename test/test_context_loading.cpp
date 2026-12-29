#include "../include/log_processor.h"
#include "../include/options.h"
#include "test_helpers.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/stat.h>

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

    StoreLogWriter writer;
    LogProcessor processor(opt, writer);
    const auto& entries = writer.getEntries();

    // One line above and one below the place, as far as the file has them. A reader sees which one is the place.
    const std::pair<int, std::vector<std::string>> cases[] = {
        {1, {"> int main() {", "    int* p = 0;"}},
        {3, {"    int* p = 0;", ">   return *p;", "  }"}},
        {4, {"    return *p;", "> }"}},
    };
    for (const auto& [place, expected] : cases) {
        std::stringstream input;
        input << "==123== Invalid read of size 4\n";
        input << "==123==    at 0x400: main (" << absPath << ":" << place << ")\n";
        input << "==123==\n";
        const size_t before = entries.size();
        processor.processStream(input);
        assert(entries.size() == before + 1);
        const auto actual = entries.back().markedContext();
        if (actual != expected) {
            std::cerr << "FAIL: Context for line " << place << ": got [";
            for (const auto& line : actual) std::cerr << "\"" << line << "\", ";
            std::cerr << "]\n";
            std::exit(1);
        }
    }

    std::ofstream(srcFile) << "only line\n";
    SourceLoader single;
    assert((single.loadContext(srcFile, 1, 1) == std::vector<std::string>{"only line"}));
    assert(single.loadContext(srcFile, 2, 1).empty());
    assert((single.loadContext("../gone/../" + srcFile, 1, 1) == std::vector<std::string>{"only line"})); // from a build folder
    const std::filesystem::path folder = "context_folder";
    std::filesystem::create_directory(folder);
    std::ofstream(folder / srcFile) << "another file\n";
    assert((single.loadContext((folder / srcFile).string(), 1, 1) == std::vector<std::string>{"another file"}));
    std::filesystem::current_path(folder);
    assert(SourceLoader().loadContext("../" + srcFile, 1, 1).empty()); // The file outside is meant, not its namesake here.
    std::filesystem::current_path("..");
    std::filesystem::remove(folder / srcFile);
    std::filesystem::remove(folder);
    std::filesystem::remove(srcFile);

    std::ostringstream warnings;
    auto* previous = std::cerr.rdbuf(warnings.rdbuf());
    SourceLoader missing; // the first one still has the lines
    assert(missing.loadContext(srcFile, 1, 1).empty());
    assert(missing.loadContext((folder / srcFile).string(), 1, 1).empty());
    std::cerr.rdbuf(previous);
    assert(warnings.str() == "Warning: No source context: dummy_source.c is not in the current directory.\n");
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
