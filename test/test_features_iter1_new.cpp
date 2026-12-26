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
    if (!keeps(S::High, "Invalid read of size 4") || !keeps(S::High, uninit)) return false;
    if (keeps(S::High, "8 bytes in 1 blocks are definitely lost")) return false;
    if (!keeps(S::Medium, "8 bytes in 1 blocks are definitely lost")) return false;
    if (keeps(S::Low, "Something else") || !keeps(S::Unknown, "Something else")) return false;
    if (LogEntry::parseSeverity("high") || LogEntry::parseSeverity("Low") != S::Low) return false;

    std::cout << "PASS: Min Severity\n";
    return true;
}

bool test_config_reload() {
    const std::string path = (std::filesystem::temp_directory_path() /
                              ("vglog_reload_" + std::to_string(getpid()) + ".json")).string();
    auto writeConfig = [&](const std::string& text) { std::ofstream(path) << text; };
    const std::string log = "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n"
                            "==12345== 8 bytes in 1 blocks are definitely lost\n==12345==    at 0x1: g (g.c:1)\n";

    // Loads `before`, replaces the file by `after`, sends SIGHUP and returns the kept entries.
    auto keptAfterReload = [&](const std::string& before, const std::string& after) {
        Options opt;
        opt.configFile = path;
        opt.trim = false;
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
    const bool ok = keptAfterReload("{}", "{}") == 2 && keptAfterReload("{}", high) == 1 &&
                    keptAfterReload(high, "{}") == 2 &&        // a removed setting is dropped
                    keptAfterReload("{}", noReads) == 1 &&     // lists reload too
                    keptAfterReload(high, "{ broken") == 1 &&  // errors keep the current filters
                    keptAfterReload(high, R"({"exclude": {"typesRegex": ["("]}})") == 1;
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

int main() {
    bool pass = true;
    pass &= test_diff_engine_stats();
    pass &= test_store_log_writer_control();
    pass &= test_config_validation();
    pass &= test_min_severity();
    pass &= test_config_reload();
    pass &= test_tcp_input();
    return pass ? 0 : 1;
}
