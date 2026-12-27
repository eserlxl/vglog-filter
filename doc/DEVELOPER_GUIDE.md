# Developer Guide

This guide is for developers who contribute to `vglog-filter`. It covers the program version, the development workflow, the code style and common problems.

## Table of Contents

- [Build Options](#build-options)
- [Versioning System](#versioning-system)
- [Testing](#testing)
- [Development Workflow](#development-workflow)
- [Adding a Parser or a Report Format](#adding-a-parser-or-a-report-format)
- [Code Quality and Best Practices](#code-quality-and-best-practices)
- [Troubleshooting for Developers](#troubleshooting-for-developers)

## Build Options

See the [Build Guide](BUILD.md) for the prerequisites, the
[options of `build.sh`](BUILD.md#buildsh-options) and the
[CMake options](BUILD.md#cmake-configuration-options).

[↑ Back to top](#developer-guide)

## Versioning System

The version is stored in the `VERSION` file at the project root. CMake reads it
at configure time and compiles it into the program. Run `vglog-filter --version`
to print it.

[↑ Back to top](#developer-guide)

## Testing

See [Running Tests](TEST_SUITE.md#running-tests) for the test commands and
[Test Suite Structure](TEST_SUITE.md#test-suite-structure) for the test files
and scripts.

[↑ Back to top](#developer-guide)

## Development Workflow

This section outlines a typical development workflow for contributing to `vglog-filter`.

### 1. Setup Your Development Environment

Install the [prerequisites](BUILD.md#prerequisites). Fork the repository on GitHub and clone your fork. Without a fork you cannot push your branch.

### 2. Build and Test Locally

Before making changes, ensure you can build the project and run its tests successfully. [Building with Tests](TEST_SUITE.md#building-with-tests) shows how to do both with one command.

### 3. Implement Changes and Iterate

As you develop, follow an iterative cycle of coding, building, and testing. Rebuild and run the tests often to catch issues early.

### 4. Commit Your Changes

When committing, ensure your commit messages adhere to the [Conventional Commits](https://www.conventionalcommits.org/) specification.

```sh
git add .
git commit -m "feat: add new feature for X functionality"
# Example: "fix(cli): resolve issue with -s option parsing"
```

**Commit Message Guidelines**:
- Use conventional commit types: `feat:`, `fix:`, `docs:`, `style:`, `refactor:`, `test:`, `chore:`
- Include scope when relevant: `feat(cli):`, `fix(versioning):`
- Use imperative mood: "add feature" not "added feature"
- Keep the first line under 72 characters
- Add detailed description after a blank line if needed

### 5. Push Your Changes

Push your branch and open a pull request against `main`. The [Contributing Guide](../.github/CONTRIBUTING.md) has a checklist for it.

```sh
git push origin your-feature-branch
```

### 6. Testing Best Practices

- **Run tests before committing**: Always ensure all tests pass locally
- **Add tests for new features**: Include both unit tests and workflow tests
- **Test edge cases**: Consider boundary conditions and error scenarios
- **Use appropriate build configurations**: Debug builds for development, performance builds for benchmarking

[↑ Back to top](#developer-guide)

## Adding a Parser or a Report Format

New source files belong to the list of `vglog-filter-lib` in `CMakeLists.txt`.
New options belong to the help text in `src/options.cpp` and to the
[Usage Guide](USAGE.md#command-line-options). See
[Writing New Tests](TEST_SUITE.md#writing-new-tests) for the tests.

A parser implements `IParser` from `include/parsers/i_parser.h`. It also needs:

- a value in `SanitizerType` in `include/options.h`, with its name in
  `src/cli_parser.cpp` for `--sanitizer` and in `src/config_loader.cpp` for the
  config file
- a member in `LogProcessor` in `include/log_processor.h`
- its place in `src/log_processor.cpp`: the constructor of `LogProcessor`
  creates the parsers and takes the one that `--sanitizer` names.
  `processLine()` chooses one for each report and decides whether lines outside
  a report are printed as text.
- the names of its own runtime functions in `isToolInternal()` and its headlines
  in `getSeverity()`, both in `src/log_entry.cpp`. An entry of unknown severity
  counts as text, not as an error.

A report format implements `ILogWriter` from `include/ilog_writer.h`. Only
`writeEntry()` is required. Open the file with `openOutputFile()`, which
compresses `.gz` and `.zst` files, and call `flushOutput()` in the destructor.
Without that call, a full disk goes unnoticed. It also needs:

- a member for its file name in `Options` in `include/options.h` and an option
  in `src/cli_parser.cpp`
- a line in `create()` in `src/log_writer_factory.cpp`
- a line in `processDiff()` in `src/main.cpp` and its own `writeDiffSummary()` if
  `--diff` writes this report too
- its file name in the list of `check_output_paths()` in `src/main.cpp`. If it
  is missing there, the report can overwrite the log that it is made from.

[↑ Back to top](#developer-guide)

## Code Quality and Best Practices

Maintaining high code quality is paramount for `vglog-filter`. Adhere to the following best practices:

### Code Style and Standards

-   **Readability**: Write clear, concise, and well-structured code. Use meaningful variable and function names.
-   **Modularity**: Design components to be modular and loosely coupled, promoting reusability and easier maintenance.
-   **Error Handling**: Implement robust error handling for all potential failure points, providing informative error messages.
-   **Performance**: Be mindful of performance, especially in critical paths. Leverage C++23 features and standard library algorithms where appropriate.
-   **Security**: Write secure code, paying attention to potential vulnerabilities like buffer overflows, uninitialized memory access, and path traversal issues. The sanitizers and CodeQL workflows are there to help.
-   **Consistency**: Follow existing coding style and conventions within the project. Automated tools like Clang-Tidy and ShellCheck help enforce this.
-   **Documentation**: Add comments to explain complex logic or non-obvious design choices. Update relevant documentation files (like this guide) when introducing new features or changing existing behavior.

### C++ Best Practices

- Use C++23 features appropriately (concepts, ranges, etc.)
- Prefer RAII and smart pointers over raw pointers
- Use `const` correctness throughout
- Leverage the standard library algorithms
- Write exception-safe code
- Use `std::string_view` for read-only string parameters
- Prefer `std::array` over C-style arrays

### Testing Best Practices

- Write tests for all new functionality
- Include both positive and negative test cases
- Test edge cases and boundary conditions
- Use descriptive test names that explain the scenario
- Keep tests independent and isolated
- Use appropriate test fixtures and setup/teardown

### Git Best Practices

- Write clear, descriptive commit messages
- Use Conventional Commits
- Keep commits focused and atomic
- Use feature branches for significant changes
- Review your changes before pushing

[↑ Back to top](#developer-guide)

## Troubleshooting for Developers

If you encounter issues during development, here are some common problems and troubleshooting tips:

### Common Build Issues

1.  **Compiler, CMake or cached settings**: See [Troubleshooting Build Issues](BUILD.md#troubleshooting-build-issues).
2.  **Permission issues**: Check file permissions and ownership in your project directory, especially after cloning or extracting.

### Common Test Failures

1.  **Unit test failures**: Examine the test output for specific assertion failures or error messages. Run the failing test individually for focused debugging.
2.  **Workflow test failures**: These often indicate issues with script logic, environment variables, or unexpected program output. Reproduce the workflow test locally step-by-step.
3.  **Sanitizer errors**: A report of AddressSanitizer or UndefinedBehaviorSanitizer is a real defect. A report of MemorySanitizer can be false, see [MemorySanitizer Limitations](MSAN_LIMITATIONS.md).
4.  **Performance test failures**: Could be due to a performance regression in your code, or an unstable test environment. Check system resources and ensure optimization flags are correctly applied.

### Debugging Tips

1.  **Use debug builds**: See [Debug Build](BUILD.md#debug-build) for the command
2.  **Enable sanitizers**: Use ASAN/MSAN builds to catch memory issues early
3.  **Use GDB**: Attach GDB to debug crashes and examine program state
4.  **Check logs**: Look for error messages and debug output
5.  **Reproduce locally**: Try to reproduce issues in your local environment

### Getting Help

-   **Project Documentation**: Always consult the `doc/` directory for comprehensive guides (e.g., [Test Suite Documentation](TEST_SUITE.md), [Build Guide](BUILD.md)).
-   **GitHub Issues**: If you encounter a bug or have a feature request, please [open an issue](https://github.com/eserlxl/vglog-filter/issues) on the GitHub repository.
-   **GitHub Discussions**: For general questions, architectural discussions, or seeking advice, consider using GitHub Discussions.
-   **Contributing Guidelines**: Ensure you review and follow the [Contributing Guidelines](../.github/CONTRIBUTING.md) before submitting pull requests.
-   **Test Workflows**: Check `test-workflows/README.md` for the list of workflow scripts.

[↑ Back to top](#developer-guide)
