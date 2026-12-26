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

The `vglog-filter` project employs a multi-layered testing strategy to ensure high quality and stability. The test suite is designed to cover various aspects of the application, from low-level unit functionality to end-to-end behavior and performance.

Key characteristics of our test suite:
-   **Comprehensive Coverage**: Includes unit tests for individual components, integration tests for module interactions, and workflow tests for end-to-end scenarios.
-   **Performance and Memory Safety**: Dedicated tests and sanitizers (AddressSanitizer, MemorySanitizer) are used to monitor performance and detect memory-related issues.
-   **Readability and Maintainability**: Tests are structured to be easy to understand, write, and maintain.
-   **Memory Safety Testing**: Dedicated MemorySanitizer tests and suppressions for detecting undefined behavior.

[↑ Back to top](#test-suite-guide)

## Running Tests

This section details how to execute the `vglog-filter` test suite locally.

### Running All Tests

The simplest way to run all C++ unit tests and shell-based workflow tests is using the main test runner script:

```bash
./run_tests.sh
```

This script will automatically build the project (if necessary) and then execute all tests. It also handles cleanup of temporary test files.

### Running C++ Unit Tests Only

If you only want to run the C++ unit and integration tests, use their dedicated runner script:

```bash
./test/run_unit_tests.sh
```

This script uses CMake and CTest to build and run all C++ tests with sanitizers enabled by default.

### Running Workflow Tests Only

To execute only the shell-based workflow tests, use their dedicated runner script:

```bash
./test-workflows/run_workflow_tests.sh
```

This script executes all workflow tests with timeout protection and detailed logging.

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

The `build.sh` script provides a way to build the project with specific configurations and run the CTest suite.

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

5.  **MemorySanitizer Issues**: If MemorySanitizer tests fail, check the `msan_suppressions.txt` file and consider adding new suppressions for known false positives.

6.  **Consult Documentation**: Review the [Build Guide](BUILD.md) for build configurations.

7.  **Open an Issue**: If you're unable to resolve the issue, please [open an issue](https://github.com/eserlxl/vglog-filter/issues) on GitHub, providing detailed information about the failure, steps to reproduce, and your environment.

[↑ Back to top](#test-suite-guide)
