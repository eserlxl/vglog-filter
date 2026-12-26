# VGLOG-FILTER C++ Test Suite

This directory contains the C++ unit tests for the vglog-filter project.

**For comprehensive testing documentation, see [TEST_SUITE.md](../doc/TEST_SUITE.md)**

## Quick Reference

### Test Files

- `test_basic.cpp` - Basic functionality tests
- `test_comprehensive.cpp` - Comprehensive feature tests
- `test_edge_cases.cpp` - Edge case and boundary condition tests
- `test_integration.cpp` - Integration tests
- `test_memory_leaks.cpp` - Memory leak detection tests
- `test_path_validation.cpp` - Path validation security tests
- `test_regex_patterns.cpp` - Regex pattern matching and replacement tests
- `test_cli_options.cpp` - Command-line argument parsing tests

### Running Tests

```bash
# Select a suite (all tests by default)
./run_tests.sh

# Run only C++ tests
./test/run_unit_tests.sh

# Manual build and run
cmake -S . -B build-test -DCMAKE_BUILD_TYPE=Debug -DDEBUG_MODE=ON -DPERFORMANCE_BUILD=OFF -DBUILD_TESTING=ON
cmake --build build-test -j4
ctest --test-dir build-test --output-on-failure
```

### Adding New Tests

1. Create a test program such as `test/test_example.cpp`.
2. Register it alongside the other tests inside `if (BUILD_TESTING)` in the root `CMakeLists.txt`.
   ```cmake
   add_test_exe(test_example "test/test_example.cpp")
   ```
3. Rebuild and run CTest. The helper creates the executable and registers it with CTest.

For test configuration and debugging, see the [Test Suite Documentation](../doc/TEST_SUITE.md).
