// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "diff_engine.h"
#include "store_log_writer.h"
#include "filter_config.h"
#include "log_entry.h"
#include "config_loader.h"
#include "file_utils.h"
#include "log_filter.h"
#include "log_processor.h"
#include "signal_handler.h"
#include <iostream>
#include <vector>
#include <cassert>
#include <arpa/inet.h>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

bool test_diff_engine_stats() {
    std::cout << "Testing DiffEngine Stats...\n";
    
    LogEntry e1; e1.signature = "sig1";
    LogEntry e2; e2.signature = "sig2";
    LogEntry e3; e3.signature = "sig3";

    std::vector<LogEntry> baseline = {e1, e2};
    std::vector<LogEntry> target = {e2, e3}; 
    // e1 is fixed (in baseline only)
    // e2 is common
    // e3 is new (in target only)

    auto result = DiffEngine::compare(baseline, target);
    auto stats = DiffEngine::computeStats(result);

    if (stats.totalNew != 1) return false;
    if (stats.totalFixed != 1) return false;
    if (stats.totalCommon != 1) return false;
    
    // Baseline total = 2.
    // Regression rate = 1/2 = 50%
    // Fix rate = 1/2 = 50%
    if (stats.regressionRate != 50.0) return false;
    if (stats.fixRate != 50.0) return false;

    std::cout << "PASS: DiffEngine Stats\n";
    return true;
}

bool test_store_log_writer_control() {
    std::cout << "Testing StoreLogWriter Control...\n";
    StoreLogWriter writer;
    
    LogEntry e;
    writer.writeEntry(e);
    writer.writeEntry(e);
    if (writer.getEntries().size() != 2) return false;

    writer.clear();
    if (!writer.getEntries().empty()) return false;

    writer.setCapacity(2);
    writer.writeEntry(e);
    writer.writeEntry(e);
    writer.writeEntry(e); // Should be dropped
    
    if (writer.getEntries().size() != 2) return false;
    if (!writer.isFull()) return false;

    std::cout << "PASS: StoreLogWriter Control\n";
    return true;
}

bool test_config_validation() {
    std::cout << "Testing Config Validation...\n";
    FilterConfig cfg;
    
    // Valid case
    if (!cfg.validate().empty()) return false;

    // PID Conflict
    cfg.includePids = {100};
    cfg.excludePids = {100, 101};
    auto errs = cfg.validate();
    if (errs.size() != 1) {
        std::cerr << "Expected 1 error, got " << errs.size() << "\n";
        return false;
    }
    if (errs[0].find("PID 100") == std::string::npos) return false;

    // Cleanup
    cfg.includePids.clear();
    cfg.excludePids.clear();

    // Thread Conflict
    cfg.includeThreads = {10, 20};
    cfg.excludeThreads = {20};
    errs = cfg.validate();
    if (errs.empty()) return false;
    
    std::cout << "PASS: Config Validation\n";
    return true;
}

bool test_min_severity() {
    auto keeps = [](LogEntry::Severity min, const char* type) {
        FilterConfig cfg;
        cfg.minSeverity = min;
        LogEntry entry;
        entry.errorType = type;
        return LogFilter(cfg).shouldKeep(entry);
    };
    using S = LogEntry::Severity;
    const char* uninit = "Conditional jump or move depends on uninitialised value(s)";
    const char* hint = "Use --track-origins=yes to see where uninitialised values come from";
    if (!keeps(S::High, "Invalid read of size 4") || !keeps(S::High, uninit)) return false;
    if (!keeps(S::High, "Use of uninitialised value of size 8") ||
        !keeps(S::High, "Syscall param write(buf) points to uninitialised byte(s)"))
        return false;
    if (keeps(S::Low, hint)) return false;
    if (keeps(S::High, "8 bytes in 1 blocks are definitely lost")) return false;
    if (!keeps(S::Medium, "8 bytes in 1 blocks are definitely lost")) return false;
    if (keeps(S::Low, "Something else") || !keeps(S::Unknown, "Something else")) return false;
    if (LogEntry::parseSeverity("high") || LogEntry::parseSeverity("Low") != S::Low) return false;

    std::cout << "PASS: Min Severity\n";
    return true;
}

// Shape of a real memcheck log: leak headers are cut from the text, and every free()/malloc()
// error starts with a frame of valgrind's own replacement library.
bool test_real_log_shape() {
    const std::string log =
        "==42== Invalid read of size 4\n==42==    at 0x1: oob(int*) (bad.cpp:6)\n==42== \n"
        "==42== Invalid free() / delete / delete[] / realloc()\n"
        "==42==    at 0x1: free (vg_replace_malloc.c:989)\n==42==    by 0x1: dbl(char*) (bad.cpp:7)\n==42== \n"
        "==42== Mismatched free() / delete / delete []\n"
        "==42==    at 0x1: free (vg_replace_malloc.c:989)\n==42==    by 0x1: main (bad.cpp:14)\n==42== \n"
        "==42== 4 bytes in 1 blocks are definitely lost in loss record 1 of 2\n"
        "==42==    at 0x1: malloc (vg_replace_malloc.c:446)\n==42==    by 0x1: leakA() (bad.cpp:12)\n==42== \n"
        "==42== 32 bytes in 1 blocks are still reachable in loss record 2 of 2\n"
        "==42==    at 0x1: malloc (vg_replace_malloc.c:446)\n==42==    by 0x1: leakB() (bad.cpp:16)\n==42== \n";
    using S = LogEntry::Severity;
    for (std::size_t jobs : {1, 4}) {
        for (auto [min, expected] : {std::pair{S::High, 3u}, {S::Medium, 4u}, {S::Low, 5u}}) {
            Options opt;
            opt.trim = false;
            opt.jobs = jobs;
            opt.uniqueOutput = true;
            opt.filter.minSeverity = min;
            auto store = std::make_unique<StoreLogWriter>();
            const StoreLogWriter& kept = *store;
            LogProcessor processor(opt, std::move(store));
            std::istringstream in(log);
            processor.processStream(in);
            if (kept.getEntries().size() != expected) {
                std::cerr << "jobs " << jobs << ": expected " << expected << ", got " << kept.getEntries().size() << "\n";
                return false;
            }
        }
    }
    LogEntry asan;
    asan.errorType = "heap-use-after-free";
    asan.rawContent = "==42==ERROR: AddressSanitizer: heap-use-after-free on address 0x1\n";
    if (asan.getSeverity() != S::High) return false;

    std::cout << "PASS: Real Log Shape\n";
    return true;
}

bool test_error_kinds() {
    LogEntry entry;
    for (const char* type : {"Invalid read of size 4", "Invalid read of size 8",
                                  "Mismatched new/delete size value: 12", "realloc() with size 0",
                                  "Argument 'size' of function malloc has a fishy (possibly negative) value: -8",
                                  "Invalid free() / delete / delete[] / realloc()",
                                  "Source and destination overlap in memcpy(0x1, 0x2, 8)"}) {
        entry.errorType = type;
        if (entry.kind() != type) return false;
    }
    entry.errorType = "8 bytes in 1 blocks are definitely lost in loss record 1 of 2";
    if (entry.kind() != "definitely lost") return false;
    entry.errorType = "16 bytes in 1 blocks are definitely lost in loss record 2 of 2";
    if (entry.kind() != "definitely lost") return false;
    entry.errorType = "blocks are incomplete";
    return entry.kind() == entry.errorType;
}

bool test_time_values() {
    auto valid = [](const char* time) {
        FilterConfig cfg;
        cfg.timeAfter = time;
        try { LogFilter filter(cfg); } catch (const std::runtime_error&) { return false; }
        return true;
    };
    if (!valid("10:00:00") || !valid("10:00:00.500") || !valid("01:00:00:00")) return false;
    if (valid("2025-01-01 10:00:00") || valid("2025-01-01") || valid("soon") || valid("")) return false;

    FilterConfig cfg;
    cfg.timeAfter = "23:00:00";
    LogEntry nextDay;
    nextDay.timestamp = "01:00:00:01.000";
    if (!LogFilter(cfg).shouldKeep(nextDay)) return false;

    std::cout << "PASS: Time Values\n";
    return true;
}

bool test_config_reload() {
    const std::string path = (std::filesystem::temp_directory_path() /
                              ("vglog_reload_" + std::to_string(getpid()) + ".json")).string();
    auto writeConfig = [&](const std::string& text) { std::ofstream(path) << text; };
    const std::string log = "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n"
                            "==12345== 8 bytes in 1 blocks are definitely lost\n==12345==    at 0x1: g (g.c:1)\n";

    // Loads `before`, replaces the file by `after`, sends SIGHUP and returns the kept entries.
    auto keptAfterReload = [&](std::size_t jobs, const std::string& before, const std::string& after) {
        Options opt;
        opt.configFile = path;
        opt.trim = false;
        opt.jobs = jobs;
        writeConfig(before);
        ConfigLoader::load(opt);
        auto store = std::make_unique<StoreLogWriter>();
        const StoreLogWriter& entries = *store;
        LogProcessor processor(opt, std::move(store));
        writeConfig(after);
        std::raise(SIGHUP);
        std::istringstream in(log);
        processor.processStream(in);
        return entries.getEntries().size();
    };

    signalHandler::installReload();
    const std::string high = R"({"filter": {"minSeverity": "High"}})";
    const std::string noReads = R"({"exclude": {"types": ["Invalid read"]}})";
    const std::string late = R"({"timeAfter": "10:00:00"})"; // the log has no times: drops all
    const std::string pidConflict = R"({"include":{"pids":[12345]},"exclude":{"pids":[12345]}})";
    const std::string threadConflict = R"({"include":{"threads":[1]},"exclude":{"threads":[1]}})";
    bool ok = true;
    for (std::size_t jobs : {1, 4}) {
        ok = ok && keptAfterReload(jobs, "{}", "{}") == 2 && keptAfterReload(jobs, "{}", late) == 0 &&
             keptAfterReload(jobs, late, "{}") == 2 && keptAfterReload(jobs, "{}", high) == 1 &&
             keptAfterReload(jobs, high, "{}") == 2 &&        // a removed setting is dropped
             keptAfterReload(jobs, "{}", noReads) == 1 &&     // lists reload too
             keptAfterReload(jobs, high, "{ broken") == 1 &&  // errors keep the current filters
             keptAfterReload(jobs, high, R"({"exclude": {"typesRegex": ["("]}})") == 1 &&
             keptAfterReload(jobs, high, pidConflict) == 1 &&
             keptAfterReload(jobs, high, threadConflict) == 1;
    }
    std::filesystem::remove(path);
    if (!ok) return false;

    std::cout << "PASS: Config Reload\n";
    return true;
}

bool test_tcp_input() {
    const int server = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    if (server < 0 || bind(server, reinterpret_cast<sockaddr*>(&addr), len) != 0 ||
        listen(server, 1) != 0 || getsockname(server, reinterpret_cast<sockaddr*>(&addr), &len) != 0)
        return false;
    const std::string uri = "tcp://127.0.0.1:" + std::to_string(ntohs(addr.sin_port));

    auto in = openInputFile(uri);
    const int client = accept(server, nullptr, nullptr);
    const std::string sent = "first\nsecond\n";
    if (write(client, sent.data(), sent.size()) != static_cast<ssize_t>(sent.size())) return false;
    close(client);
    close(server);
    std::stringstream received;
    received << in->rdbuf();
    if (received.str() != sent) return false;

    for (const std::string bad : {"tcp://", "tcp://host", "tcp://:80", "tcp://127.0.0.1:0",
                                  "tcp://127.0.0.1:65536", "tcp://127.0.0.1:8x"}) {
        try {
            (void)openInputFile(bad);
            return false;
        } catch (const std::runtime_error& e) {
            if (std::string(e.what()).find("Invalid address") == std::string::npos) return false;
        }
    }
    std::cout << "PASS: TCP Input\n";
    return true;
}

bool test_leak_frames_and_banner() {
    auto parse = [](const std::string& log, bool scrubRaw = true) {
        Options opt;
        opt.trim = false;
        opt.scrubRaw = scrubRaw;
        auto store = std::make_unique<StoreLogWriter>();
        const StoreLogWriter& kept = *store;
        LogProcessor processor(opt, std::move(store));
        std::istringstream in(log);
        processor.processStream(in);
        return kept.getEntries();
    };

    // Leak with a single frame keeps both its headline (with time and thread) and its frame.
    const auto oneFrame = parse(
        "==00:00:00:01.250 7== Thread 2: 16 bytes in 1 blocks are definitely lost in loss record 1 of 1\n"
        "==00:00:00:01.250 7==    at 0x1: leak (l.c:5)\n");
    if (oneFrame.size() != 1) return false;
    const auto& single = oneFrame[0];
    if (single.rawContent.find("definitely lost") == std::string::npos ||
        single.errorType != "16 bytes in 1 blocks are definitely lost in loss record 1 of 1" ||
        single.timestamp != "00:00:00:01.250" || single.tid != 2)
        return false;
    if (single.stackFrames.size() != 1 || single.stackFrames[0].function != "leak" ||
        single.stackFrames[0].location != "l.c:5" || single.getPrimaryFrame() != &single.stackFrames[0])
        return false;

    // Leak starting with malloc keeps every frame while getPrimaryFrame() skips Valgrind's wrapper.
    const std::string mallocLeakLog =
        "==1== 40 bytes in 1 blocks are definitely lost in loss record 1 of 1\n"
        "==1==    at 0x1: malloc (vg_replace_malloc.c:431)\n"
        "==1==    by 0x2: leak (l.c:5)\n"
        "==1==    by 0x3: main (l.c:9)\n";
    for (bool scrub : {true, false}) {
        const auto mallocLeak = parse(mallocLeakLog, scrub);
        if (mallocLeak.size() != 1) return false;
        const auto& e = mallocLeak[0];
        if (e.rawContent.find("definitely lost") == std::string::npos) return false;
        if (e.stackFrames.size() != 3 || e.stackFrames[0].function != "malloc" ||
            e.stackFrames[1].function != "leak" || e.stackFrames[2].function != "main")
            return false;
        if (!e.stackFrames[0].isToolInternal() || e.stackFrames[1].isToolInternal())
            return false;
        const auto* primary = e.getPrimaryFrame();
        if (!primary || primary->function != "leak" || primary->location != "l.c:5") return false;
    }

    // All-internal stack falls back to its first frame.
    const auto onlyInternal = parse(
        "==1== Invalid read of size 4\n"
        "==1==    at 0x4C2: malloc (vg_replace_malloc.c:299)\n");
    if (onlyInternal.size() != 1 || onlyInternal[0].getPrimaryFrame() != &onlyInternal[0].stackFrames[0])
        return false;

    // Nameless frames stay intact after scrubbing and keep the block classified as a High error.
    const auto nameless = parse(
        "==1== realloc() with size 0\n"
        "==1==    at 0x1: ???\n");
    if (nameless.size() != 1 || nameless[0].stackFrames.size() != 1 ||
        nameless[0].stackFrames[0].function != "???" ||
        !nameless[0].stackFrames[0].location.empty() || !nameless[0].isError() ||
        nameless[0].getSeverity() != LogEntry::Severity::High)
        return false;

    // Banner and closing summary are not errors, so StoreLogWriter receives no entry.
    const auto banner = parse(
        "==1== Memcheck, a memory error detector\n"
        "==1== Copyright (C) 2002-2024, and GNU GPL'd, by Julian Seward et al.\n"
        "==1==    definitely lost: 40 bytes in 1 blocks\n"
        "==1==    indirectly lost: 0 bytes in 0 blocks\n"
        "==1== ERROR SUMMARY: 1 errors from 1 contexts (suppressed: 0 from 0)\n");
    if (!banner.empty())
        return false;

    std::cout << "PASS: Leak Frames And Banner\n";
    return true;
}

int main() {
    bool pass = true;
    pass &= test_diff_engine_stats();
    pass &= test_store_log_writer_control();
    pass &= test_config_validation();
    pass &= test_min_severity();
    pass &= test_real_log_shape();
    pass &= test_error_kinds();
    pass &= test_time_values();
    pass &= test_config_reload();
    pass &= test_tcp_input();
    pass &= test_leak_frames_and_banner();
    return pass ? 0 : 1;
}
