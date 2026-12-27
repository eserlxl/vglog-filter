# Test Suite Guide

This guide provides a comprehensive overview of the `vglog-filter` test suite, including its structure, how to run tests, and how to contribute new tests. A robust test suite is crucial for ensuring the reliability, correctness, and performance of the application.

## Table of Contents

- [Overview of the Test Suite](#overview-of-the-test-suite)
- [Running Tests](#running-tests)
  - [Running All Tests](#running-all-tests)
  - [Running C++ Unit Tests Only](#running-c-unit-tests-only)
  - [Running Workflow Tests Only](#running-workflow-tests-only)
  - [Running Individual Tests](#running-individual-tests)
  - [Building with Tests](#building-with-tests)
- [Test Suite Structure](#test-suite-structure)
  - [C++ Unit and Integration Tests (`test/`)](#c-unit-and-integration-tests-test)
  - [Workflow Tests (`test-workflows/`)](#workflow-tests-test-workflows)
- [Writing New Tests](#writing-new-tests)
  - [Writing C++ Unit Tests](#writing-c-unit-tests)
  - [Writing Workflow Tests](#writing-workflow-tests)
- [Continuous Integration (CI) Testing](#continuous-integration-ci-testing)
- [Troubleshooting Test Failures](#troubleshooting-test-failures)

## Overview of the Test Suite

The suite has two parts:

-   C++ test programs in `test/`. CTest runs them.
-   Bash scripts in `test-workflows/`. They check the built program.

[↑ Back to top](#test-suite-guide)

## Running Tests

To run the C++ tests, use a [debug build](BUILD.md#debug-build) in a folder of its own:

```bash
cmake -S . -B build-debug -DCMAKE_BUILD_TYPE=Debug -DDEBUG_MODE=ON -DPERFORMANCE_BUILD=OFF
cmake --build build-debug -j4
ctest --test-dir build-debug --output-on-failure
```

In the project folder, this changes only `build-debug/`. The tests also use
short-lived files in the temporary folder.

The runner scripts write only to the build directory and to `test_results/` in the
project folder. Each run replaces the files of the last one.

| Runner | Runs | Builds in | Needs |
|--------|------|-----------|-------|
| `./run_tests.sh` | C++ tests, then workflow scripts | `build-test/` | The same as the next row |
| `./test/run_unit_tests.sh` | C++ tests with address and undefined behavior checks | `build-test/` | CMake, a C++23 compiler and its sanitizer libraries |
| `./test-workflows/run_workflow_tests.sh` | Workflow scripts | Nothing | A program in `build/` or `build-test/`, or its path in `VGLOG_FILTER` |
| `./build.sh tests` | C++ tests, then workflow scripts | `build/` | CMake and a C++23 compiler |

Each of them ends with an error if a test or a script fails. The check with
MemorySanitizer is skipped without a [build for it](MSAN_LIMITATIONS.md#msan-build-setup).
No runner makes this build.

When run manually, `cleanup_tests.sh` deletes:

-   `/tmp/vglog-filter-test-*`: files and folders, also those of other checkouts.
-   `test_*`, `vglog-filter` and `*.o`: untracked files directly in the project folder.
    Files that Git ignores are deleted too. This part needs a Git checkout.

### Running All Tests

```bash
./run_tests.sh
```

The script shows a menu and waits five seconds for your choice. Without a choice it runs all tests.
Set `TEST_SUITE` to skip the menu: `0` for all tests, `1` for the workflow scripts,
`2` for the C++ tests.

```bash
TEST_SUITE=2 ./run_tests.sh
```

### Running C++ Unit Tests Only

```bash
./test/run_unit_tests.sh
```

The logs are in `test_results/`.

### Running Workflow Tests Only

```bash
./test-workflows/run_workflow_tests.sh
```

`test_results/summary.txt` has the counts and `test_results/detailed.log` the output
of all scripts. A script that runs longer than 300 seconds fails. `TEST_TIMEOUT` sets
another limit in seconds.

### Running Individual Tests

After building with tests enabled, use CTest to list and run them.
Replace `NAME` with a test name from the list or a regular expression.
Use your build directory in place of `build` if it differs.

```bash
ctest --test-dir build -N
ctest --test-dir build -R NAME
```

For an individual workflow script, see [Workflow Tests](#workflow-tests-test-workflows).

### Building with Tests

`build.sh` can build with other options and then run the tests.

```bash
# Build with the default flags and run all tests
./build.sh tests

# Build with debug flags and run the tests
./build.sh tests debug

# Build with performance optimizations, extra warnings, and run all tests
./build.sh tests performance warnings
```

[↑ Back to top](#test-suite-guide)

## Test Suite Structure

The `vglog-filter` test suite is organized into distinct directories, each serving a specific purpose.

```
vglog-filter/
├── test/
│   ├── README.md
│   ├── options_builder.h
│   ├── run_unit_tests.sh
│   ├── smoke_test.sh
│   ├── test_helpers.h
│   └── test_*.cpp
└── test-workflows/
    ├── README.md
    ├── run_workflow_tests.sh
    ├── test_helper.sh
    ├── test_msan_fix.sh
    ├── test_msan_simulation.sh
    ├── simple_msan_test.sh
    ├── msan_suppressions.txt
    └── test-msan-fix.txt
```

### C++ Unit and Integration Tests (`test/`)

This directory contains C++ source files for unit and integration tests. These tests are compiled into separate executables and use a lightweight testing framework with custom assertion macros.

-   **`test_helpers.h`**: Assertion macros and common functions. `process_log()`, for example, returns the entries that the program makes from a log.
-   **`smoke_test.sh`**: Quick smoke test script for basic functionality verification.
-   **`run_unit_tests.sh`**: Main script for building and running all C++ unit tests with CMake and CTest.

### Workflow Tests (`test-workflows/`)

See [Test Workflows](../test-workflows/README.md) for the scripts in this
directory.

-   **`msan_suppressions.txt`**: named in `memory-sanitizer.yml`, but without effect: MemorySanitizer
    ignores the option `suppressions`.

[↑ Back to top](#test-suite-guide)

## Writing New Tests

Contributions of new tests are highly encouraged! When adding new features or fixing bugs, always consider writing corresponding tests to ensure correctness and prevent regressions.

### Writing C++ Unit Tests

1.  **Choose the Right File**: If your test relates to an existing module, add it to the corresponding `test_*.cpp` file. Otherwise, create a new `test_your_feature.cpp` file.
2.  **Include `test_helpers.h`**: This header provides common assertion macros and utility functions.
3.  **Structure Your Test**: Use the existing test patterns. Typically, tests are functions that perform operations and use assertion macros (e.g., `TEST_ASSERT`, `TEST_PASS`) to verify results.
    ```cpp
    #include "test_helpers.h"
    #include "path_to_your_module.h"

    // Example test function
    bool test_new_feature_scenario_1() {
        // Arrange: Set up test data
        std::string input = "...";
        std::string expected_output = "...";

        // Act: Call the function/module under test
        std::string actual_output = your_module::process(input);

        // Assert: Verify the results
        TEST_ASSERT(actual_output == expected_output, "Test scenario 1 failed");
        TEST_PASS("New feature scenario 1 works correctly");
        return true;
    }

    // Main test runner function
    int main() {
        bool all_passed = true;
        all_passed &= test_new_feature_scenario_1();
        // Add more test functions here
        
        return all_passed ? 0 : 1;
    }
    ```
4.  **Add to `CMakeLists.txt`**: Ensure your new `.cpp` file is added to the `add_test_exe` function calls in the main `CMakeLists.txt` so it gets compiled.
5.  **Run Locally**: Execute `./test/run_unit_tests.sh` to verify your new test passes.

### Writing Workflow Tests

1.  Place your new shell script in `test-workflows/`.
2.  Add its name to the list in `run_workflow_tests.sh`. Other scripts are not run.
3.  Use the functions in `test_helper.sh`: `find_program` finds the build, `expect`
    compares the output and the exit code of a command.
4.  End with 0 for success and with 77 if something that the script needs is missing.
    The runner counts 77 as skipped and every other code as a failure.
5.  Run the new script locally.

[↑ Back to top](#test-suite-guide)

## Continuous Integration (CI) Testing

Key CI workflows related to testing include:

-   `test.yml`
-   `comprehensive-test.yml`
-   `debug-build-test.yml`
-   `memory-sanitizer.yml`
-   `cross-platform.yml`
-   `performance-benchmark.yml`

[↑ Back to top](#test-suite-guide)

## Troubleshooting Test Failures

If your tests fail, follow these steps to diagnose and resolve the issue:

1.  **Examine Test Output**: The first step is always to carefully read the output of the failing test. It often provides specific error messages, assertion failures, or diffs that pinpoint the problem.

2.  **Reproduce Locally**: Use the build configuration and test command that
    failed. See [Running Individual Tests](#running-individual-tests).

3.  **Use a Debugger**: For C++ test failures, attach a debugger (like GDB) to the
    failing test executable.

4.  **Clean Build**: Sometimes, stale build artifacts can cause issues. Perform a clean build and re-run tests:
    ```bash
    ./build.sh clean
    ./build.sh tests
    ```

5.  **MemorySanitizer Issues**: A report in `simple_msan_test.sh` can be false. See [MemorySanitizer Limitations](MSAN_LIMITATIONS.md).

6.  **Consult Documentation**: Review the [Build Guide](BUILD.md) for build configurations.

7.  **Open an Issue**: If you're unable to resolve the issue, please [open an issue](https://github.com/eserlxl/vglog-filter/issues) on GitHub, providing detailed information about the failure, steps to reproduce, and your environment.

[↑ Back to top](#test-suite-guide)
