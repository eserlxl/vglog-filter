#include "config_loader.h"
#include "log_entry.h"
#include "stats_printer.h"
#include "options.h"
#include "test_helpers.h"
#include "log_processor.h"

#include <sstream>
#include <cstdio>
#include <fstream>
#include <string>
#include <filesystem>

// 1. Test Semantic Helpers
bool test_semantic_helpers() {
    LogEntry entry;
    
    entry.errorType = "Invalid read of size 4";
    if (!entry.isInvalidAccess()) {
        std::cerr << "FAIL: isInvalidAccess false for 'Invalid read'" << std::endl;
        return false;
    }
    
    entry.errorType = "definitely lost: 10 bytes";
    if (!entry.isLeak()) {
        std::cerr << "FAIL: isLeak false for 'definitely lost'" << std::endl;
        return false;
    }
    
    entry.errorType = "Conditional jump or move depends on uninitialised value(s)";
    if (!entry.isUninitialized()) {
        std::cerr << "FAIL: isUninitialized false for 'uninitialised'" << std::endl;
        return false;
    }
    
    entry.tid = 1;
    if (!entry.hasThreadInfo()) {
        std::cerr << "FAIL: hasThreadInfo false when tid set" << std::endl;
        return false;
    }
    
    TEST_PASS("test_semantic_helpers");
    return true;
}

// 2. Test Stats Printer
bool test_stats_printer() {
    LogStats stats;
    stats.linesRead = 100;
    stats.errorCounts["Invalid read"] = 5;
    
    std::string filename = "test_stats_out.txt";
    std::FILE* fp = std::fopen(filename.c_str(), "w");
    if (!fp) return false;
    
    // Test Text Format
    StatsPrinter::print(stats, fp, StatsPrinter::Format::Text);
    std::fclose(fp);
    
    // Read back
    std::ifstream ifs(filename);
    std::string content((std::istreambuf_iterator<char>(ifs)),
                        (std::istreambuf_iterator<char>()));
    
    if (content.find("Lines Read:      100") == std::string::npos) {
        std::cerr << "FAIL: Text output missing lines read" << std::endl;
        return false;
    }
    
    // Test JSON Format
    fp = std::fopen(filename.c_str(), "w");
    StatsPrinter::print(stats, fp, StatsPrinter::Format::Json);
    std::fclose(fp);
    
    ifs.open(filename); // Reopen needed? or std::ifstream needs reset
    std::ifstream ifs2(filename);
    std::string jsonContent((std::istreambuf_iterator<char>(ifs2)),
                            (std::istreambuf_iterator<char>()));
                            
    if (jsonContent.find("\"linesRead\":100") == std::string::npos) {
        std::cerr << "FAIL: JSON output missing linesRead. Content: '" << jsonContent << "'" << std::endl;
        return false;
    }
    
    std::filesystem::remove(filename);
    TEST_PASS("test_stats_printer");
    return true;
}

// 3. Every key of the config file: ConfigLoader::load() reads what Options::dump() writes
bool test_config_round_trip() {
    const std::string configFile = "test_iter4_config.json";
    const std::string suppressionFile = "test_iter4_config.supp";
    std::ofstream(suppressionFile) << "{\n   sample\n   Memcheck:Leak\n   fun:malloc\n}\n";
    const std::string text =
        R"({"depth":3,"context":4,"jobs":2,"rotateSizeMb":5,"rotateBackups":6,"trim":false,"scrubRaw":true,)"
        R"("json":false,"jsonArray":true,"detailedJson":false,"detailedStats":true,"unique":false,"strict":true,)"
        R"("verbose":false,"githubActions":true,"statsFormat":"json","statsFile":"s.json","sanitizer":"asan",)"
        R"("color":"never","timeAfter":"00:00:01","timeBefore":"00:05:00","markers":["M1","M2"],)"
        R"("suppressions":["test_iter4_config.supp"],)"
        R"("exclude":{"types":["T1"],"functions":["f1"],"files":["a.c"],"stack":["s1"],"typesRegex":["^T"],)"
        R"("functionsRegex":["^f"],"pids":[7,8],"threads":[2]},)"
        R"("include":{"types":["T2"],"functions":["f2"],"files":["b.c"],"stack":["s2"],"typesRegex":["T$"],)"
        R"("functionsRegex":["f$"],"pids":[9],"threads":[3,4]},)"
        R"("filter":{"minSeverity":"Medium","maxErrors":11}})" "\n";
    const auto load = [&](const std::string& content) {
        std::ofstream(configFile) << content;
        Options opt;
        opt.configFile = configFile;
        ConfigLoader::load(opt);
        return opt;
    };
    const auto dump = [](const Options& opt) {
        std::ostringstream out;
        opt.dump(out);
        return out.str();
    };

    const Options opt = load(text);
    TEST_ASSERT(dump(opt) == text, "A loaded config is dumped as it was: " + dump(opt));
    TEST_ASSERT(opt.depth == 3 && opt.contextLines == 4 && opt.jobs == 2 &&
                    opt.rotation.rotateSizeMb == 5 && opt.rotation.rotateBackups == 6, "Numbers");
    TEST_ASSERT(!opt.trim && opt.scrubRaw && !opt.jsonOutput && opt.jsonArray && !opt.detailedJson &&
                    opt.detailedStats && !opt.uniqueOutput && opt.strictMode && !opt.verbose &&
                    opt.githubActions, "True or false");
    using Texts = std::vector<std::string>;
    using Ids = std::vector<int32_t>;
    const FilterConfig& f = opt.filter;
    TEST_ASSERT(opt.statsFormat == Options::StatsFormat::json && opt.statsFile == "s.json" &&
                    opt.sanitizerType == SanitizerType::Asan && opt.colorMode == ColorMode::Never &&
                    f.timeAfter == "00:00:01" && f.timeBefore == "00:05:00", "Texts");
    TEST_ASSERT((opt.markers == Texts{"M1", "M2"} && f.suppressionRules.size() == 1), "Lists");
    TEST_ASSERT((f.excludeTypes == Texts{"T1"} && f.excludeFunctions == Texts{"f1"} &&
                 f.excludeSourcePaths == Texts{"a.c"} && f.excludeStackPatterns == Texts{"s1"} &&
                 f.excludeTypesRegex == Texts{"^T"} && f.excludeFunctionsRegex == Texts{"^f"} &&
                 f.excludePids == Ids{7, 8} && f.excludeThreads == Ids{2}), "Exclude");
    TEST_ASSERT((f.includeTypes == Texts{"T2"} && f.includeFunctions == Texts{"f2"} &&
                 f.includeSourcePaths == Texts{"b.c"} && f.includeStackPatterns == Texts{"s2"} &&
                 f.includeTypesRegex == Texts{"T$"} && f.includeFunctionsRegex == Texts{"f$"} &&
                 f.includePids == Ids{9} && f.includeThreads == Ids{3, 4}), "Include");
    TEST_ASSERT(f.minSeverity == LogEntry::Severity::Medium && f.maxErrors == 11, "Filter");

    std::string flipped = text;
    for (std::size_t pos = 0; (pos = flipped.find_first_of("tf", pos + 1)) != std::string::npos;) {
        if (flipped.compare(pos - 1, 5, ":true") == 0) flipped.replace(pos, 4, "false");
        else if (flipped.compare(pos - 1, 6, ":false") == 0) flipped.replace(pos, 5, "true");
    }
    TEST_ASSERT(dump(load(flipped)) == flipped, "The other value of each switch: " + dump(load(flipped)));
    const std::string defaults = dump(Options{});
    TEST_ASSERT(dump(load(defaults)) == defaults, "The defaults: " + defaults);

    std::filesystem::remove(configFile);
    std::filesystem::remove(suppressionFile);
    TEST_PASS("test_config_round_trip");
    return true;
}

int main() {
    bool passed = true;
    passed &= test_semantic_helpers();
    passed &= test_stats_printer();
    passed &= test_config_round_trip();
    return passed ? 0 : 1;
}
