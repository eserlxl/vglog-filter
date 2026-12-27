# Codebase Feature Audit (Iteration 1)

Written in January 2026 and kept as a record. This report is not updated. The
[Usage Guide](../../../../doc/USAGE.md) describes what the program does today.

## Existing capabilities that are under-exposed or incomplete

1.  **Severity Logic**: `LogEntry::getSeverity()` exists but is not used in `LogFilter`. Providing a `--min-severity` option would allow users to filter out low-priority noise (e.g. only show High severity errors).
2.  **Compression Support**: `file_utils.cpp` supports `.gz` via `popen`. This logic is hard-coded and extensible. Adding support for `.zst` (Zstandard) and `.bz2` would modernize the tool.
3.  **Parallel Processing**: `LogProcessor::processStreamParallel` is implemented but restricted by `!opt.streamMode && !opt.monitorMemory`. It could be made more robust or default-enabled for large files.
4.  **Stats Reporting**: `LogStats` collects data but `saveStatsJson` is manually triggered. Automated periodic stats dumping or stats-on-signal would be better.

## Missing features logically implied by current design

1.  **Socket Input**: The tool reads from `stdin` or files. A systems tool often needs to read from a TCP socket or Unix Domain Socket (log stream integration).
2.  **Configuration Reload**: `SignalHandler` captures signals but only for stopping. SIGHUP should trigger a reload of the configuration file.
3.  **Structured Output Formats**: `Json` is supported. `YAML` and `CSV` internal writers exist but might need full exposure in the CLI (verified `Options.h` has them). NDJSON (Newline Delimited JSON) is often preferred for streaming logging logs.

## High-risk correctness or safety issues

1.  **popen Shell Injection**: `openInputFile` and `openOutputFile` construct shell commands using the filename. While `sanitize_path_for_file_access` might help, a robust solution should avoid shell execution or use stricter escaping.
2.  **Exception swallowing in Parallel Mode**: `LogProcessor::processBlock` catches exceptions. If `strictMode` is false, they are just stats. In a thread pool, ensuring exceptions propagate or are reported correctly is critical.
3.  **Raw Pointer in `processStreamCFile`**: Uses `FILE*`. Modernize to RAII wrappers where possible (already partly done with `FileHandle` in utils).

## API usability gaps and misuse risks

1.  **Polymorphic Writers**: `LogProcessor` takes `std::unique_ptr<ILogWriter>`. The factory logic is in `processInputFiles`. The API could be cleaner if `LogProcessor` was agnostic to the output destination source (stream vs file).
2.  **Options Monolith**: `Options` struct is large. Grouping configuration (Input, Output, Filter) would be cleaner.

## Missing tests blocking safe feature expansion

1.  **Parallel Parsing Tests**: Need rigorous tests for `processStreamParallel` with various block sizes and error conditions to ensure no data loss.
2.  **Signal Handling Tests**: Logic for SIGHUP reload needs specific integration tests.

## Areas that must remain unchanged

1.  **Valgrind Parsing Logic**: The core `ValgrindParser` regexes seem tuned. Unless bugs are found, avoid rewriting the parsing regexes to maintain compatibility.
2.  **CMake Build Structure**: The build system is well-defined. Maintain the existing targets.

## Summary of Changes (Since Last Iteration)
N/A (First Iteration)
