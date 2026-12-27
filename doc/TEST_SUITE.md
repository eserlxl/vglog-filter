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
-   Bash scripts in `test-workflows/`. Three of them are about MemorySanitizer.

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

The runner scripts do more, and **they delete files**. Read this table before you start one:

| Runner | Runs | Builds in | Deletes | Needs |
|--------|------|-----------|---------|-------|
| `./run_tests.sh` | Workflow scripts, then C++ tests | `build-test/` | Everything in the next two rows, and the clean-up files | Everything in the next two rows |
| `./test/run_unit_tests.sh` | C++ tests with address and undefined behavior checks | `build-test/` | `test_results/ctest_detailed.log` | CMake, a C++23 compiler and its sanitizer libraries |
| `./test-workflows/run_workflow_tests.sh` | Workflow scripts | Nothing | The folder `test_results/` in the current directory, with all its files | `build-msan/bin/Debug/vglog-filter` |
| `./build.sh tests` | C++ tests, then workflow scripts | `build/` | The folder `test_results/` and the clean-up files | CMake, a C++23 compiler and `build-msan/bin/Debug/vglog-filter` |

The clean-up files are:

-   `/tmp/vglog-filter-test-*`: files and folders, also those of other checkouts.
-   `test_*`, `vglog-filter` and `*.o`: untracked files directly in the project folder.
    Files that Git ignores are deleted too. This part needs a Git checkout.

Do not keep valuable untracked files in a checkout where you use the runners.
Start the runners from the project folder.

`simple_msan_test.sh` and `test_msan_fix.sh` fail if `build-msan/bin/Debug/vglog-filter`
does not exist. No runner builds it: see [MSAN Build Setup](MSAN_LIMITATIONS.md#msan-build-setup).
`test_msan_simulation.sh` always fails, because it looks for functions that the source
does not have. So every runner that starts the workflow scripts ends with an error,
even if all C++ tests pass.

### Running All Tests

```bash
./run_tests.sh
```

The script shows a menu and waits five seconds for your choice. Without a choice it runs all tests.
Set `TEST_SUITE` to skip the menu: `0` for all tests, `1` for the workflow scripts,
`2` for the C++ tests. The clean-up runs at the end for every choice.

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

The output of each script is in `test_results/`. A script that runs longer than
300 seconds fails.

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

`build.sh` can build with other options and then run the tests. The clean-up runs
before the C++ tests, and again after them if they pass.

```bash
# Build in default (Release) mode and run all tests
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
│   ├── run_unit_tests.sh
│   ├── smoke_test.sh
│   └── test_helpers.h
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

-   **`test_helpers.h`**: Contains common assertion macros and temporary file utilities.
-   **`smoke_test.sh`**: Quick smoke test script for basic functionality verification.
-   **`run_unit_tests.sh`**: Main script for building and running all C++ unit tests with CMake and CTest.

### Workflow Tests (`test-workflows/`)

See [Test Workflows](../test-workflows/README.md) for the scripts in this
directory.

-   **`msan_suppressions.txt`**: MemorySanitizer suppressions for known false positives.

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
2.  Use the common functions in `test_helper.sh` to set up the test.
3.  Create input files, run `vglog-filter`, and check the output and exit code.
4.  Run the new script locally.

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

5.  **MemorySanitizer Issues**: If a MemorySanitizer script fails, first check what it needs. See [Running Tests](#running-tests).

6.  **Consult Documentation**: Review the [Build Guide](BUILD.md) for build configurations.

7.  **Open an Issue**: If you're unable to resolve the issue, please [open an issue](https://github.com/eserlxl/vglog-filter/issues) on GitHub, providing detailed information about the failure, steps to reproduce, and your environment.

[↑ Back to top](#test-suite-guide)
