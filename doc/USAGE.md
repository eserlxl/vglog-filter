# Usage Guide: vglog-filter

This guide provides comprehensive instructions on how to use `vglog-filter` to process Valgrind log files. Valgrind is an instrumentation framework for building dynamic analysis tools. It is commonly used for memory debugging, detecting memory leaks, and profiling. `vglog-filter` enhances Valgrind's utility by cleaning and normalizing its often verbose and inconsistent output.

It covers installation, basic usage, command-line options, and practical examples to help you effectively clean and analyze your Valgrind output.

## Table of Contents

- [Key Features](#key-features)
- [Installation](#installation)
  - [Prerequisites](#prerequisites)
  - [Building from Source](#building-from-source)
- [Basic Usage](#basic-usage)
- [Input and Output](#input-and-output)
- [Command-Line Options](#command-line-options)
  - [Filtering and Deduplication Options](#filtering-and-deduplication-options)
  - [Processing Mode Options](#processing-mode-options)
  - [Monitoring and Information Options](#monitoring-and-information-options)
- [Practical Examples](#practical-examples)
  - [Filtering a Log File](#filtering-a-log-file)
  - [Piping Valgrind Output Directly](#piping-valgrind-output-directly)
  - [Monitoring Progress and Memory](#monitoring-progress-and-memory)
  - [Keeping All Log Entries](#keeping-all-log-entries)
  - [Using a Custom Marker](#using-a-custom-marker)
  - [Adjusting Deduplication Depth](#adjusting-deduplication-depth)
  - [Viewing Raw (Unscrubbed) Output](#viewing-raw-unscrubbed-output)
  - [Combining Multiple Options](#combining-multiple-options)
  - [Processing Multiple Files](#processing-multiple-files)
- [Exit Codes](#exit-codes)
- [Troubleshooting Common Usage Issues](#troubleshooting-common-usage-issues)

## Key Features

`vglog-filter` is a powerful command-line utility designed to streamline the analysis of Valgrind memory error logs. By processing raw Valgrind output, it transforms verbose and often inconsistent logs into a clean, concise, and actionable format. Its key features include:

-   **Automated Deduplication**: Intelligently identifies and removes duplicate stack traces and error reports. This significantly reduces log file size, eliminates redundant information, and improves readability, allowing developers to focus on unique issues.
-   **Dynamic Data Normalization**: Scrubs non-deterministic elements such as memory addresses, process IDs, and `at:` line numbers. This crucial step makes log comparisons consistent and reliable across different Valgrind runs, facilitating automated analysis and regression testing.
-   **Flexible Input/Output**: Supports processing logs from specified files or directly from standard input (stdin). This flexibility allows for seamless integration into CI/CD pipelines, automated scripting workflows, and real-time analysis of Valgrind output.
-   **Customizable Filtering**: Allows users to define a custom marker string to delineate the relevant section of a log file for processing. This is particularly useful for large logs that contain setup or teardown information, ensuring only the critical error reports are analyzed. Alternatively, the entire log can be processed.
-   **Performance Monitoring**: Provides options to monitor real-time processing progress and report peak memory usage. These metrics are invaluable for handling very large Valgrind outputs, helping users understand resource consumption and optimize their analysis workflows.
-   **Memory-Efficient File Processing**: Scans seekable files for the last marker before processing entries.

## Installation

To use `vglog-filter`, you need to build it from its source code. For detailed instructions, refer to the [Build Guide](BUILD.md).

### Prerequisites

Before building `vglog-filter`, ensure you have the following tools installed on your system:

- **C++ Compiler**: GCC 13+ or Clang 17+ with C++23 support
- **CMake**: Version 3.16 or higher
- **Make**: GNU Make or Ninja build system
- **Git**: For cloning the repository (optional, for development)

On most Linux distributions, you can install these prerequisites with:

```bash
# Ubuntu/Debian
sudo apt-get update
sudo apt-get install build-essential cmake git

# CentOS/RHEL/Fedora
sudo dnf install gcc-c++ cmake make git

# Arch Linux
sudo pacman -S base-devel cmake git
```

### Building from Source

The project includes a convenient `build.sh` script that handles the CMake configuration and compilation process.

```bash
./build.sh --help
```

```
vglog-filter build script

Usage:
  build.sh [performance] [warnings] [debug] [clean] [tests] [-j N] [--build-dir DIR]
  build.sh --help

Options/Modes:
  performance        Enable performance optimizations (mutually exclusive with debug)
  warnings           Enable extra compiler warnings
  debug              Enable debug mode (mutually exclusive with performance)
  clean              Remove the build directory and reconfigure
  tests              Build and run tests (ctest if available)
  -j, --jobs N       Parallel build jobs (default: 8)
  --build-dir DIR    Build directory (default: build)
  -h, --help         Show this help

Environment overrides:
  BUILD_DIR=/path/to/build   Set build directory
  JOBS=N                     Set parallel build jobs
```

**Quick Start:**
```bash
# Clone the repository (if not already done)
git clone https://github.com/your-username/vglog-filter.git
cd vglog-filter

# Build with performance optimizations
./build.sh performance

# The executable will be available at build/bin/vglog-filter
```

[↑ Back to top](#usage-guide)

## Basic Usage

`vglog-filter` reads Memcheck, DRD, and AddressSanitizer reports from files or standard input. A PID-prefixed empty line ends the current Valgrind entry for that process. A Helgrind report can span several paragraphs, each of which becomes its own entry.

The general syntax is:

```bash
vglog-filter [OPTIONS] [INPUT_FILE]
```

-   `[OPTIONS]`: Optional flags to control `vglog-filter`'s behavior (e.g., `-p` for progress, `-M` for memory monitoring).
-   `[INPUT_FILE]`: The path to the Valgrind log file you want to process. If omitted, `vglog-filter` will read from standard input.

By default, `vglog-filter` processes log entries after the last occurrence of the marker `Successfully downloaded debug` in each input. It processes the whole input if it contains no marker. It then deduplicates identical stack traces and normalizes dynamic data (like memory addresses) to make logs comparable.

[↑ Back to top](#usage-guide)

## Input and Output

`vglog-filter` is designed to be flexible with its input and output streams.

### Input Sources

1.  **From a File**: Provide the path to your Valgrind log file as an argument:
    ```bash
    vglog-filter my_valgrind_log.txt > filtered_output.txt
    ```
2.  **From Standard Input (Stdin)**: If no `INPUT_FILE` is specified, `vglog-filter` will read from stdin. This is ideal for piping output directly from `valgrind` or other tools.
    ```bash
    valgrind --leak-check=full ./my_program 2>&1 | vglog-filter > filtered_output.txt
    ```
    *Note: `2>&1` redirects Valgrind's stderr (where it typically writes logs) to stdout, so it can be piped.*
3.  **Explicit Stdin**: You can also explicitly specify stdin using the `-` argument:
    ```bash
    vglog-filter - < my_valgrind_log.txt
    ```
4.  **From a Compressed File**: Files ending in `.gz` or `.zst` are decompressed on the fly with the `gzip` or `zstd` program, which must be installed.
    ```bash
    vglog-filter my_valgrind_log.txt.zst
    ```
5.  **From a TCP Server**: `tcp://HOST:PORT` connects to a server and reads the log from it until the connection closes. IPv6 addresses go in brackets (`tcp://[::1]:9000`). The connection is not encrypted.
    ```bash
    vglog-filter tcp://127.0.0.1:9000
    ```

### Output Destination

`vglog-filter` writes its processed output to standard output (stdout). You can redirect this output to a file, pipe it to another command, or display it directly on the console.

```bash
# Redirect to a file
vglog-filter input.log > output.log

# Display directly on console
vglog-filter input.log

# Pipe to another command (e.g., less for pagination)
vglog-filter input.log | less
```

`--csv-output FILE` and `--yaml-output FILE` also write the errors to a file; a name ending in `.gz` or `.zst` compresses it.

`--markdown-report FILE` writes a Markdown report to `FILE`, for normal runs and for `--diff` comparisons.

[↑ Back to top](#usage-guide)

## Command-Line Options

`vglog-filter` provides several command-line options to customize its behavior. These options can be combined to achieve specific filtering and processing outcomes.

### Filtering and Deduplication Options

-   `-k, --keep-debug-info`
    -   **Purpose**: Processes the whole input and shows entries as they are read, even from a pipe.
    -   **Use Case**: When you want to analyze the complete log, including setup and initialization information.
    -   **Example**: `vglog-filter -k full_log.log`

-   `-d N, --depth N`
    -   **Purpose**: The error kind always belongs to the unique signature; `N` counts the stack frames after it. A higher depth considers more context, leading to more precise (but potentially fewer) deduplications. This parameter helps fine-tune the balance between aggressive deduplication and preserving distinct error patterns.
    -   **`N=0`**: Uses unlimited depth, meaning all stack frames are considered for the signature, providing the most precise deduplication.
    -   **Default**: If not specified, a default depth of 1 is used, which typically offers a good balance for common Valgrind outputs.
    -   **Range**: Valid values are 0 to 1000. Values outside this range will result in an error.
    -   **Performance Impact**: Higher depth values may increase processing time but provide more accurate deduplication.
    -   **Example**: `vglog-filter -d 5 raw.log` (uses first 5 lines for signature)

-   `-m S, --marker S`
    -   **Purpose**: Specifies a custom marker string (`S`) to delineate the relevant section of the log. Only log entries *after* the last occurrence of this custom marker will be processed (unless `-k` is used). This is useful for logs that contain preamble or postamble information you wish to ignore.
    -   **Default**: `Successfully downloaded debug`
    -   **Limit**: Maximum length of 1024 characters. Longer markers will result in an error.
    -   **Use Case**: When your application uses a different marker or when you want to focus on a specific section of the log.
    -   **Example**: `vglog-filter -m "--- TEST START ---" my_log.log`

-   `-v, --verbose`
    -   **Purpose**: Disables the scrubbing (normalization) of non-deterministic elements like memory addresses, process IDs, and `at:` line numbers. The output will be the raw Valgrind log, but still filtered and deduplicated based on other options. Use this if you need to inspect the exact memory addresses or other dynamic data.
    -   **Use Case**: Debugging specific memory issues where exact addresses are needed, or when comparing logs from the same run.
    -   **Example**: `vglog-filter -v raw.log`

-   `--include-thread N`
    -   Keeps Valgrind entries from thread `N`. Each process starts at thread `1`. Standalone thread lines, with or without a name, set the thread for subsequent entries. Repeat the option to include several threads.

-   `--min-severity S`
    -   **Purpose**: Keeps only errors of severity `S` (`Low`, `Medium` or `High`) or above.
    -   **High**: invalid reads, writes, frees and jumps, mismatched frees, uninitialised values, overlapping copies, fatal signals, AddressSanitizer or ThreadSanitizer errors, and any other error with a stack trace that is not a leak. **Medium**: lost memory, including direct and indirect LeakSanitizer leaks. **Low**: memory that is still reachable.
    -   **Limit**: Anything else (banners, summaries, and other blocks without a stack or known severity) is dropped by this option, whichever level is given.
    -   **Config file**: `{"filter": {"minSeverity": "High"}}`
    -   **Example**: `vglog-filter --min-severity High raw.log`

-   `--after T`, `--before T`
    -   **Purpose**: Keeps only errors logged from, or up to, time `T`, written `HH:MM:SS` or `HH:MM:SS.mmm`. Dates are not supported.
    -   **Requirement**: The log needs times. `valgrind --time-stamp=yes` writes the time since the program started. Errors without a time are dropped.
    -   **Config file**: `{"timeAfter": "00:01:00", "timeBefore": "00:02:00"}`
    -   **Example**: `vglog-filter --after 00:01:00 raw.log`

-   `--context N`
    -   **Purpose**: Shows up to `N` lines of source code around the primary stack frame (`0` disables context, maximum `100`).
    -   **Limit**: Reads only files inside the current folder (symbolic links are followed); files outside it are skipped with a warning.
    -   **Example**: `vglog-filter --context 3 raw.log`

### Config File

Use `--config FILE` to load settings from a JSON object. `--dump-config FILE` writes the current settings in the same format, with every key. Every key can be left out; an empty text or list means that nothing is set.

-   **Priority**: Command-line options override the file, in any order of the arguments. Filter lists, suppression files and markers of both are combined. The default marker is used only when neither names one.
-   **Refused files**: A file that cannot be read, an unknown key, a value of the wrong type or outside its limits (`depth` 0–1000, `context` 0–100, `jobs` 1–256, `rotateBackups` 0–1000) ends the program with exit code 1.
-   **Not in the file**: The names of output files (`-o`, `--csv-output` and the other reports) and `--diff`, because runs that share a config file would overwrite one another's files. `rotateSizeMb` therefore needs `-o` on the command line.

```json
{
  "depth": 1,
  "context": 0,
  "jobs": 1,
  "rotateSizeMb": 0,
  "rotateBackups": 1,
  "trim": true,
  "scrubRaw": true,
  "json": false,
  "jsonArray": false,
  "detailedJson": false,
  "detailedStats": false,
  "unique": false,
  "strict": false,
  "verbose": false,
  "githubActions": false,
  "statsFormat": "text",
  "statsFile": "stats.json",
  "sanitizer": "auto",
  "timeAfter": "00:01:00",
  "timeBefore": "00:02:00",
  "color": "auto",
  "markers": ["Successfully downloaded debug"],
  "suppressions": ["memcheck.supp"],
  "exclude": {
    "types": ["Invalid read"],
    "functions": ["helper"],
    "files": ["third_party/"],
    "stack": ["^==.*foo"],
    "typesRegex": ["^Invalid"],
    "functionsRegex": ["^test_"],
    "pids": [1234],
    "threads": [2]
  },
  "include": {
    "types": ["definitely lost"],
    "functions": ["main"],
    "files": ["src/"],
    "stack": ["main"],
    "typesRegex": ["lost"],
    "functionsRegex": ["^app_"],
    "pids": [5678],
    "threads": [1]
  },
  "filter": {
    "minSeverity": "Low",
    "maxErrors": 0
  }
}
```

-   `statsFormat`: `"text"` or `"json"`.
-   `sanitizer`: `"auto"`, `"valgrind"`, or `"asan"`.
-   `color`: `"auto"`, `"always"`, or `"never"` (`true` and `false` mean `"always"` and `"never"`).
-   `verbose`: `true` also switches `scrubRaw` off (like `-v`), unless `scrubRaw` is set in the same file.
-   `jsonArray`, `detailedJson`: `true` also switches `json` on (like `--json-array` and `--detailed-json`).
-   `suppressions`: file paths resolved relative to the current folder, just like `--suppressions`.
-   `filter.minSeverity`: `"Low"`, `"Medium"`, or `"High"`.

Sending `SIGHUP` to a running `vglog-filter` re-reads the filters from its config file (`exclude`, `include`, `suppressions`, `filter.minSeverity`, `timeAfter` and `timeBefore`). The reload takes over the filters, not the limit `filter.maxErrors` or other settings. The new filters apply from the next input line, and entries held back for trimming use the latest filters when they are processed. If the file cannot be read or is invalid, a warning is printed and the current filters stay. Without a config file, `SIGHUP` ends the program as usual.

### Processing Mode Options

-   `-s, --stream`
    -   Accepted for compatibility. It has no effect.

-   `--strict`
    -   **Purpose**: Enables strict parsing mode. Processing stops with a non-zero exit code if a block has no valid non-zero PID or no error type, or if parsing a block fails.
    -   **Example**: `vglog-filter --strict raw.log`

-   `--rotate-size-mb N`
    -   **Purpose**: Rotates the output file once writing the next entry would exceed `N` MB (`0` disables rotation, which is the default).
    -   **Requirement**: Requires `-o`/`--output`.
    -   **Example**: `vglog-filter --rotate-size-mb 10 -o filtered.log raw.log`

-   `--rotate-backups N`
    -   **Purpose**: Keeps up to `N` rotated backup files (`FILE.1` through `FILE.N`) when `--rotate-size-mb` triggers a rotation. Has no effect unless `--rotate-size-mb` is non-zero.
    -   **Default**: `1`. Setting `0` starts the output file again without keeping a backup.
    -   **Range**: `0` to `1000`.
    -   **Example**: `vglog-filter --rotate-size-mb 10 --rotate-backups 5 -o filtered.log raw.log`

### Monitoring and Information Options

-   `-p, --progress`
    -   **Purpose**: Displays a real-time progress bar during processing. This is particularly useful for large log files to track the tool's progress and estimate completion time.
    -   **Use Case**: Processing large files where you want to monitor progress and estimate remaining time.
    -   **Output**: Shows percentage complete, processed size, and total size.
    -   **Example**: `vglog-filter -p large_log.log`

-   `-M, --memory`
    -   **Purpose**: Monitors and reports peak memory usage at different stages of the processing. This helps in understanding the tool's resource consumption and identifying potential memory bottlenecks, especially with very large inputs.
    -   **Use Case**: Performance analysis, debugging memory issues, or optimizing processing workflows.
    -   **Output**: Reports peak memory usage in MB at the end of processing.
    -   **Example**: `vglog-filter -M my_log.log`

-   `-V, --version`
    -   **Purpose**: Displays the current version of `vglog-filter`.
    -   **Use Case**: Verifying the installed version or checking for updates.
    -   **Example**: `vglog-filter --version`

-   `-h, --help`
    -   **Purpose**: Displays a brief help message with available command-line options and their usage.
    -   **Use Case**: Quick reference for available options and syntax.
    -   **Example**: `vglog-filter --help`

[↑ Back to top](#usage-guide)

## Practical Examples

Here are several practical examples demonstrating how to use `vglog-filter` in various scenarios.

### Filtering a Log File

To process a Valgrind log file and save the cleaned output to another file:

```bash
# 1. Generate a raw Valgrind log (redirect stderr to a file)
valgrind --leak-check=full ./your_program 2> raw_valgrind.log

# 2. Filter the log and save the cleaned output
vglog-filter raw_valgrind.log > filtered_valgrind.log
```

### Piping Valgrind Output Directly

With default trimming, entries from a pipe appear at the end of the input because a later marker can discard earlier entries. Use `-k` to see entries as they are read.

```bash
valgrind --leak-check=full --show-leak-kinds=all ./your_program 2>&1 | vglog-filter -k
```

To save the piped and filtered output to a file:

```bash
valgrind --leak-check=full --show-leak-kinds=all ./your_program 2>&1 | vglog-filter > filtered_output.log
```

### Monitoring Progress and Memory

When dealing with extremely large log files, monitoring progress and memory usage provides valuable feedback:

```bash
vglog-filter --progress --memory very_large_valgrind.log > filtered.log
```

This command will display a progress bar and report peak memory usage at the end of processing.

### Keeping All Log Entries

If you want `vglog-filter` to process the entire log file without skipping content before the marker:

```bash
vglog-filter --keep-debug-info my_full_log.log > processed_full_log.log
```

### Using a Custom Marker

If your Valgrind logs include a custom string to mark the start of relevant output:

```bash
vglog-filter --marker "=== START OF VALGRIND REPORT ===" my_custom_log.log > cleaned_log.log
```

### Adjusting Deduplication Depth

To control how many lines are considered for deduplication signatures:

```bash
# Use only the first 3 lines of each error block for deduplication
vglog-filter --depth 3 raw.log > deduplicated_by_3_lines.log

# Use the entire error block for deduplication (most precise)
vglog-filter --depth 0 raw.log > fully_deduplicated.log
```

### Viewing Raw (Unscrubbed) Output

If you need to see the Valgrind output with memory addresses and other dynamic data intact (but still filtered and deduplicated):

```bash
vglog-filter --verbose raw.log > unscrubbed_filtered.log
```

### Combining Multiple Options

You can combine multiple options for sophisticated processing:

```bash
# Process entire file with custom marker, high deduplication depth, and monitoring
vglog-filter -k -m "TEST_START" -d 5 -p -M complex_log.log > processed.log

# Stream processing with progress monitoring for very large files
vglog-filter -s -p -M huge_log.log > filtered.log
```

### Processing Multiple Files

To process multiple Valgrind log files:

```bash
# Process each file individually
for logfile in logs/*.log; do
    vglog-filter "$logfile" > "filtered_$(basename "$logfile")"
done

# Or concatenate and process together
cat logs/*.log | vglog-filter > combined_filtered.log
```

[↑ Back to top](#usage-guide)

## Exit Codes

-   **`0`** means the run completed successfully, including with empty input.
-   **`1`** means an error occurred, such as invalid arguments, an input that could not be opened or read, or output that could not be written. The readable part of an input is still processed.
-   **`130`** means SIGINT or SIGTERM interrupted the run. The program writes the results and statistics for the input it processed and finishes the reports. If an error also occurs, the exit code is `1`.

Always check the exit code in scripts to ensure `vglog-filter` completed as expected.

[↑ Back to top](#usage-guide)

## Troubleshooting Common Usage Issues

If you encounter problems while using `vglog-filter`, consider the following:

1.  **No Output or Unexpected Output**:
    -   **Check Input**: Ensure the `INPUT_FILE` path is correct and the file exists and is readable. If piping, verify that the upstream command (e.g., `valgrind`) is correctly redirecting its output to stdout.
    -   **Marker Issue**: If the final marker discards entries you expected to see, use `--keep-debug-info` (`-k`) to process the entire input.
    -   **Empty Input**: If the input file is empty, `vglog-filter` will issue a warning and exit successfully. Check if your input source is indeed providing data.

2.  **"File not found" or "Permission denied" Errors**:
    -   **Path**: Double-check the absolute or relative path to your input file.
    -   **Permissions**: Ensure you have read permissions for the input file and write permissions for the output directory if you're redirecting output to a new file.

3.  **Invalid Option Errors**:
    -   **Syntax**: Verify that you are using the correct option syntax (e.g., `-d N` requires a number, `-m S` requires a string).
    -   **Typos**: Check for typos in option names (e.g., `--progess` instead of `--progress`).

4.  **Performance Issues / High Memory Usage**:
    -   **Pipes**: With trimming enabled, memory use grows with the input after the most recent marker. Use `-k` for immediate output.
    -   **Monitor**: Use `--memory` (`-M`) to get insights into memory consumption and `--progress` (`-p`) to see if processing is stuck.

5.  **Output Still Contains Dynamic Data**:
    -   If you expect memory addresses or other dynamic elements to be scrubbed but they are still present, ensure you are *not* using the `--verbose` (`-v`) option, as this disables scrubbing.

6.  **Build Issues**:
    -   If you encounter problems during the build process, refer to the `build.sh` script's help message (`./build.sh --help`) and ensure all [Prerequisites](#prerequisites) are met.

7.  **Deduplication Issues**:
    -   **Too Much Deduplication**: If you're losing important information due to aggressive deduplication, try increasing the `--depth` parameter.
    -   **Not Enough Deduplication**: If you're seeing too many duplicates, try decreasing the `--depth` parameter or use `--depth 0` for maximum precision.

If you're still facing issues, refer to the [FAQ](FAQ.md) or [Developer Guide](DEVELOPER_GUIDE.md) for more in-depth troubleshooting and development information.

[↑ Back to top](#usage-guide)

## Contributing

We welcome contributions to `vglog-filter`! If you're interested in improving this tool, please refer to our [Contributing Guide](../../.github/CONTRIBUTING.md) for detailed instructions on how to set up your development environment, propose changes, and submit pull requests.

Your contributions help make `vglog-filter` better for everyone.

[↑ Back to top](#usage-guide)
