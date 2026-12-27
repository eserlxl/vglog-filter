# Codebase Feature Design (Iteration 1)

Written in January 2026 and kept as a record. This report is not updated. The
[Usage Guide](../../../../doc/USAGE.md) describes what the program does today.

Status: severity filtering, `tcp://` input, SIGHUP reload and `.zst` support are implemented. `udp://` input is not.

## 1. Severity Filtering

### Proposed API
*   CLI Option: `--min-severity <Level>`
    *   Values: `Low`, `Medium`, `High`.
    *   Default: `Unknown` (Show all).
*   Config File: `filter.minSeverity`.

### Behavioral Contracts
*   If `minSeverity` is set, `LogFilter` evaluates `entry.getSeverity()`.
*   If `entry.getSeverity() < minSeverity`, the entry is discarded (filtered).
*   `Unknown` severity is the lowest priority: `Unknown` < `Low` < `Medium` < `High`.
    *   If user asks for `Low`, `Unknown` is dropped.
    *   If user asks for `High`, only `High` is kept.

### Exact Signatures
*   `LogFilter::shouldKeep(const LogEntry&)`: existing.
*   `FilterConfig`: add `Severity minSeverity = Severity::Unknown;`.

## 2. Socket Input Support

### Proposed API
*   Input file argument supports URI schemes: `tcp://<host>:<port>`, `udp://<port>` (listen).
*   Validates URI format.

### Implementation Details
*   New helper: `socket_utils::openTcp`.
*   Uses `sys/socket.h` for POSIX systems.
*   `openInputFile` (in `file_utils`) detects `tcp://` prefix.
    *   Creates socket, connects.
    *   Returns `std::unique_ptr<std::istream>` wrapping the connection.

### Errors
*   Connection refused -> Throw exception (caught by `main`/`processInputFiles`).
*   Timeout -> System defaults.

## 3. Configuration Reload (SIGHUP)

### Proposed API
*   Signal `SIGHUP` triggers configuration reload from `opt.configFile`.
*   If no config file was specified, SIGHUP ends the process as usual.

### Implementation Details
*   `SignalHandler`: Add `std::atomic<bool> reloadRequested`.
*   `LogProcessor`:
    *   Check `signalHandler::isReloadRequested()` in processing loops.
    *   Call `reloadConfig()`, which applies the file to the command line filters again (`Options::cliFilter`).
    *   Keep the current filters when the file cannot be loaded.

## 4. Zstandard Compression

### Proposed API
*   Transparent support for `.zst` files in input and output.

### Implementation Details
*   `openInputFile`: Check `.zst` extension -> `popen("zstd -dc ...")`.
*   `openOutputFile`: Check `.zst` extension -> `popen("zstd ...")`.

## Backward Compatibility
*   All changes are additive. Default behavior (no severity filter, file input) remains unchanged.

## Required Tests
1.  `test_features_iter1_new.cpp`:
    *   Verify `LogFilter` respects `minSeverity`.
    *   Verify TCP input over loopback.
    *   Verify `Zstd` pipes (requires `zstd` installed, mock if missing?).
        *   Will check for `zstd` binary presence, skip if missing.
2.  `test_signal_handling` (manual/integration): Send SIGHUP and check logic (can mock `SignalHandler`).
