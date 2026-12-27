# VGLOG-FILTER C++ Test Suite

This directory contains the C++ unit tests for the vglog-filter project.

**For comprehensive testing documentation, see [TEST_SUITE.md](../doc/TEST_SUITE.md)**

## Quick Reference

### Test Files

Each `test_*.cpp` is a test program of its own. `test_cli_invocations.cpp` starts the
built `vglog-filter`; the others call its functions. `test_helpers.h` holds what they
share, and `options_builder.h` sets options for a test.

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
