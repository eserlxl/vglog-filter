#include "log_processor.h"
#include "options.h"
#include "log_writer.h"
#include "test_helpers.h"
#include "threading/thread_pool.h"
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <iostream>
#include <new>
#include <pthread.h>
#include <sstream>
#include <stdexcept>
#include <unistd.h>
#include <vector>

// What the program may still start or allocate; negative means no limit.
static std::atomic<int> allowedThreads{-1};
static std::atomic<int> allowedAllocations{-1};

static bool refused(std::atomic<int>& allowed) {
    if (allowed > 0) {
        --allowed;
        return false;
    }
    return allowed == 0;
}

// Stands in for the function of the C library, so that a refusal does not depend on the limits of the machine.
extern "C" int pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*start)(void*), void* arg) {
    static const auto real = reinterpret_cast<decltype(&pthread_create)>(dlsym(RTLD_NEXT, "pthread_create"));
    return refused(allowedThreads) ? EAGAIN : real(thread, attr, start, arg);
}

// Not inline: GCC would warn that malloc() and "delete", or "new" and free(), do not match.
[[gnu::noinline]] void* operator new(std::size_t size) {
    void* memory = refused(allowedAllocations) ? nullptr : std::malloc(size);
    if (!memory) {
        throw std::bad_alloc();
    }
    return memory;
}
[[gnu::noinline]] void operator delete(void* memory) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

// Define a simple in-memory writer for capturing output
class CapturingWriter : public ILogWriter {
public:
    void writeEntry(const LogEntry& entry) override {
        entries.push_back(entry);
    }
    void writeStatsJson(const LogStats&, const std::string&) const override {}
    void writeRaw(const std::string&) override {}
    void writeStats(const LogStats&) override {}
    void setUseColor(bool) override {}
    void flush() override {}
    void writeDiffSummary(const DiffEngine::DiffStats&) override {}

    std::vector<LogEntry> entries;
};

std::string generate_dummy_log(int blocks, int pidBase = 1000) {
    std::stringstream ss;
    for (int i = 0; i < blocks; ++i) {
        const int pid = pidBase + i;
        ss << "==" << pid << "== Invalid read of size 4\n";
        ss << "==" << pid << "==    at 0x400: func" << pid << " (file.c:1)\n";
        ss << "==" << pid << "==    by 0x500: main (main.c:1)\n";
        ss << "==" << pid << "==  Address 0x123 is 0 bytes inside a block of size 4 alloc'd\n";
        ss << "==" << pid << "==    at 0x600: malloc (vg_replace_malloc.c:2)\n";
        ss << "==" << pid << "== \n";
    }
    return ss.str();
}

bool stats_equal(const LogStats& a, const LogStats& b) {
    return a.linesRead == b.linesRead &&
           a.bytesProcessed == b.bytesProcessed &&
           a.blocksFound == b.blocksFound &&
           a.uniqueBlocks == b.uniqueBlocks &&
           a.filteredCount == b.filteredCount &&
           a.parseErrors == b.parseErrors &&
           a.errorCounts == b.errorCounts &&
           a.errorCountsByPid == b.errorCountsByPid &&
           a.errorCountsByTid == b.errorCountsByTid;
}

bool test_parallel_consistency() {
    const std::string input1 = generate_dummy_log(100, 1000);
    const std::string input2 = generate_dummy_log(100, 2000);

    // Serial Run (two streams through one processor)
    Options optSerial;
    optSerial.jobs = 1;
    optSerial.sanitizerType = SanitizerType::Valgrind;
    optSerial.streamMode = false;

    auto writerSerial = std::make_unique<CapturingWriter>();
    auto* wsPtr = writerSerial.get();
    LogProcessor serialProcessor(optSerial, std::move(writerSerial));

    std::stringstream ssSerial1(input1);
    std::stringstream ssSerial2(input2);
    serialProcessor.processStream(ssSerial1);
    serialProcessor.processStream(ssSerial2);

    // Parallel Run (two streams through one processor)
    Options optParallel;
    optParallel.jobs = 4;
    optParallel.sanitizerType = SanitizerType::Valgrind;
    optParallel.streamMode = false;

    auto writerParallel = std::make_unique<CapturingWriter>();
    auto* wpPtr = writerParallel.get();
    LogProcessor parallelProcessor(optParallel, std::move(writerParallel));

    std::stringstream ssParallel1(input1);
    std::stringstream ssParallel2(input2);
    parallelProcessor.processStream(ssParallel1);
    parallelProcessor.processStream(ssParallel2);

    TEST_ASSERT(wsPtr->entries.size() == 200, "Serial found 200 blocks across two streams");
    TEST_ASSERT(wpPtr->entries.size() == 200, "Parallel found 200 blocks across two streams");

    for (size_t i = 0; i < wsPtr->entries.size(); ++i) {
        if (wsPtr->entries[i] != wpPtr->entries[i]) {
            std::cerr << "Entry mismatch at index " << i << ": pid "
                      << wsPtr->entries[i].pid << " != " << wpPtr->entries[i].pid << "\n";
            return false;
        }
    }

    TEST_ASSERT(stats_equal(serialProcessor.getStats(), parallelProcessor.getStats()),
                "Serial and parallel stats match across two streams");
    TEST_ASSERT(parallelProcessor.getStats().bytesProcessed == input1.size() + input2.size(),
                "bytesProcessed accumulates across multiple inputs");

    TEST_PASS("Parallel Consistency (200 blocks in order across two streams)");
    return true;
}

bool test_parallel_strict_mode() {
    const std::string badLog =
        generate_dummy_log(20, 1000) +
        "==0== Invalid read of size 4\n"
        "==0==    at 0x400: broken (file.c:1)\n\n" +
        generate_dummy_log(20, 2000);

    auto runStrict = [&](size_t jobs, std::vector<LogEntry>& outEntries, size_t& blocksFound) {
        Options opt;
        opt.jobs = jobs;
        opt.strictMode = true;
        opt.sanitizerType = SanitizerType::Valgrind;
        auto writer = std::make_unique<CapturingWriter>();
        auto* wPtr = writer.get();
        LogProcessor processor(opt, std::move(writer));

        bool threw = false;
        try {
            std::stringstream ss(badLog);
            processor.processStream(ss);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        outEntries = wPtr->entries;
        blocksFound = processor.getStats().blocksFound;

        // A subsequent valid stream on the same processor must still work cleanly.
        if (threw) {
            std::stringstream recovery(generate_dummy_log(5, 3000));
            processor.processStream(recovery);
            if (wPtr->entries.size() != outEntries.size() + 5) {
                return false;
            }
        }
        return threw;
    };

    std::vector<LogEntry> serialEntries;
    std::vector<LogEntry> parallelEntries;
    size_t serialBlocksFound = 0;
    size_t parallelBlocksFound = 0;

    TEST_ASSERT(runStrict(1, serialEntries, serialBlocksFound), "Serial strictMode threw");
    TEST_ASSERT(runStrict(4, parallelEntries, parallelBlocksFound), "Parallel strictMode (jobs=4) threw");
    TEST_ASSERT(serialEntries == parallelEntries,
                "Entries written before strict error match between serial and parallel");
    TEST_ASSERT(serialBlocksFound == parallelBlocksFound,
                "blocksFound on strict error matches between serial and parallel");

    TEST_PASS("Parallel Strict Mode (jobs=4 throws with matching state)");
    return true;
}

bool test_parallel_stream_mode_marker() {
    const std::string log =
        generate_dummy_log(30, 1000) +
        "==999== MARKER\n" +
        generate_dummy_log(30, 2000);

    auto run = [&](size_t jobs, std::vector<LogEntry>& outEntries, LogStats& outStats) {
        Options opt;
        opt.jobs = jobs;
        opt.streamMode = true;
        opt.trim = true;
        opt.markers = {"MARKER"};
        opt.sanitizerType = SanitizerType::Valgrind;
        auto writer = std::make_unique<CapturingWriter>();
        auto* wPtr = writer.get();
        LogProcessor processor(opt, std::move(writer));
        std::stringstream ss(log);
        processor.processStream(ss);
        outEntries = wPtr->entries;
        outStats = processor.getStats();
    };

    std::vector<LogEntry> serialEntries;
    std::vector<LogEntry> parallelEntries;
    LogStats serialStats;
    LogStats parallelStats;
    run(1, serialEntries, serialStats);
    run(4, parallelEntries, parallelStats);

    TEST_ASSERT(serialEntries.size() == 30, "Stream mode kept 30 blocks after marker");
    TEST_ASSERT(serialEntries == parallelEntries, "Stream mode parallel output matches serial");
    TEST_ASSERT(stats_equal(serialStats, parallelStats), "Stream mode parallel stats match serial");

    TEST_PASS("Parallel Stream Mode with Marker");
    return true;
}

bool test_parallel_read_error_drains() {
    const std::string oversizedLine(1024 * 1024 + 16, 'x');
    // Block 10 is still open when the oversized line throws, so 9 entries precede the bad line
    // and block 10 must be discarded before a subsequent input.
    const std::string log = generate_dummy_log(9, 1000) + "==1009== Invalid read of size 4\n" + oversizedLine + "\n" +
                            generate_dummy_log(5, 2000);
    const std::string nextLog = generate_dummy_log(3, 3000);

    auto run = [&](size_t jobs, std::vector<LogEntry>& beforeErr, std::vector<LogEntry>& afterNext) {
        Options opt;
        opt.jobs = jobs;
        opt.sanitizerType = SanitizerType::Valgrind;
        auto writer = std::make_unique<CapturingWriter>();
        auto* wPtr = writer.get();
        LogProcessor processor(opt, std::move(writer));
        bool threw = false;
        try {
            std::stringstream ss(log);
            processor.processStream(ss);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        beforeErr = wPtr->entries;
        if (threw) {
            std::stringstream next(nextLog);
            processor.processStream(next);
            afterNext = wPtr->entries;
        }
        return threw;
    };

    std::vector<LogEntry> serialBefore, parallelBefore;
    std::vector<LogEntry> serialAfter, parallelAfter;
    TEST_ASSERT(run(1, serialBefore, serialAfter), "Serial threw on oversized line");
    TEST_ASSERT(run(4, parallelBefore, parallelAfter), "Parallel threw on oversized line");
    TEST_ASSERT(serialBefore.size() == 9, "Serial wrote the 9 completed blocks before the bad line");
    TEST_ASSERT(serialBefore == parallelBefore,
                "Parallel drained the same entries before the bad line as serial");
    TEST_ASSERT(serialAfter.size() == 12 && serialAfter == parallelAfter,
                "Failed input left no partial block for the next input");

    TEST_PASS("Parallel Read Error Drains Prior Entries");
    return true;
}

bool test_parallel_all_inputs_and_max_errors() {
    const std::string input = generate_dummy_log(40, 4000);
    std::vector<std::string> lines;
    {
        std::istringstream iss(input);
        std::string line;
        while (std::getline(iss, line)) {
            lines.push_back(line);
        }
    }

    auto runLines = [&](size_t jobs, size_t maxErrors, std::vector<LogEntry>& out, LogStats& st) {
        Options opt;
        opt.jobs = jobs;
        opt.filter.maxErrors = maxErrors;
        opt.sanitizerType = SanitizerType::Valgrind;
        auto writer = std::make_unique<CapturingWriter>();
        auto* wPtr = writer.get();
        LogProcessor processor(opt, std::move(writer));
        processor.processLines(lines);
        out = wPtr->entries;
        st = processor.getStats();
    };

    std::vector<LogEntry> sLines, pLines;
    LogStats sLinesStats, pLinesStats;
    runLines(1, 0, sLines, sLinesStats);
    runLines(4, 0, pLines, pLinesStats);
    TEST_ASSERT(sLines.size() == 40 && sLines == pLines, "processLines matches serial with jobs=4");
    TEST_ASSERT(stats_equal(sLinesStats, pLinesStats), "processLines stats match serial with jobs=4");

    std::vector<LogEntry> sMax, pMax;
    LogStats sMaxStats, pMaxStats;
    runLines(1, 10, sMax, sMaxStats);
    runLines(4, 10, pMax, pMaxStats);
    TEST_ASSERT(sMax.size() == 10 && sMax == pMax, "maxErrors output matches serial with jobs=4");
    TEST_ASSERT(stats_equal(sMaxStats, pMaxStats), "maxErrors stats match serial with jobs=4");

    auto runCFile = [&](size_t jobs, std::vector<LogEntry>& out, LogStats& st) {
        std::FILE* fp = std::tmpfile();
        if (!fp)
            return false;
        const size_t written = std::fwrite(input.data(), 1, input.size(), fp);
        std::rewind(fp);
        if (written != input.size()) {
            std::fclose(fp);
            return false;
        }
        Options opt;
        opt.jobs = jobs;
        opt.sanitizerType = SanitizerType::Valgrind;
        auto writer = std::make_unique<CapturingWriter>();
        auto* wPtr = writer.get();
        LogProcessor processor(opt, std::move(writer));
        processor.processStreamCFile(fp);
        std::fclose(fp);
        out = wPtr->entries;
        st = processor.getStats();
        return true;
    };

    std::vector<LogEntry> sCFile, pCFile;
    LogStats sCFileStats, pCFileStats;
    TEST_ASSERT(runCFile(1, sCFile, sCFileStats), "Serial processStreamCFile succeeded");
    TEST_ASSERT(runCFile(4, pCFile, pCFileStats), "Parallel processStreamCFile succeeded");
    TEST_ASSERT(sCFile.size() == 40 && sCFile == pCFile, "processStreamCFile matches serial with jobs=4");
    TEST_ASSERT(stats_equal(sCFileStats, pCFileStats), "processStreamCFile stats match serial with jobs=4");

    TEST_PASS("Parallel processLines, processStreamCFile, and maxErrors");
    return true;
}

bool test_thread_pool_refused_threads() {
    // A pool that waits for ever has to fail the test.
    alarm(20);

    for (const auto& [allowed, limit] : {std::pair{&allowedThreads, 2}, std::pair{&allowedAllocations, 5}}) {
        std::atomic<int> done{0};
        *allowed = limit;
        {
            ThreadPool pool(8);
            TEST_ASSERT(allowed->exchange(-1) == 0, "The pool used what it was allowed");
            for (int i = 0; i < 100; ++i) {
                pool.enqueue([&done] { ++done; });
            }
        }
        TEST_ASSERT(done == 100, "A pool with a part of its threads ran all tasks");

        *allowed = 0;
        bool threw = false;
        try {
            ThreadPool pool(8);
        } catch (const std::exception&) {
            threw = true;
        }
        *allowed = -1;
        TEST_ASSERT(threw, "A pool without any thread threw");
    }
    alarm(0);

    TEST_PASS("Thread Pool with Refused Threads");
    return true;
}

int main() {
    bool pass = true;
    pass &= test_thread_pool_refused_threads();
    pass &= test_parallel_consistency();
    pass &= test_parallel_strict_mode();
    pass &= test_parallel_stream_mode_marker();
    pass &= test_parallel_read_error_drains();
    pass &= test_parallel_all_inputs_and_max_errors();
    if (pass) {
        std::cout << "All Parallel Consistency Tests Passed" << std::endl;
        return 0;
    }
    return 1;
}
