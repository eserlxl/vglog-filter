# Build Guide

## Table of Contents

- [Prerequisites](#prerequisites)
- [Standard Build](#standard-build)
- [Install](#install)
- [Build Types](#build-types)
  - [Debug Build](#debug-build)
  - [Release Build](#release-build)
  - [Sanitized Builds](#sanitized-builds)
- [Advanced Build Options](#advanced-build-options)
- [Cross-Compilation](#cross-compilation)
- [Troubleshooting Build Issues](#troubleshooting-build-issues)

## Prerequisites

-   A C++23 compiler and standard library with `std::ranges::contains`. GCC has
    it since version 13. On Linux, Clang normally uses the library of the
    installed GCC.
-   CMake 3.20 or newer.
-   Make, or Ninja with `CMAKE_GENERATOR=Ninja` in the environment. The build
    script also requires Bash.
-   At run time, `gzip` for `.gz` files and `zstd` for `.zst` files.

The program is built and tested on Linux. It uses POSIX and GNU interfaces.

### Debian and Ubuntu

Ubuntu 24.04 installs GCC 13. Ubuntu 22.04 installs GCC 11, which is too old.

```sh
sudo apt-get update
sudo apt-get install build-essential cmake
```

### Arch Linux

```sh
sudo pacman -S base-devel cmake gcc
```

[↑ Back to top](#build-guide)

## Standard Build

Run the build script from the project directory.

```sh
git clone https://github.com/eserlxl/vglog-filter.git
cd vglog-filter
./build.sh
```

The executable is then `build/bin/vglog-filter`. Add its directory to your
`PATH` to run the examples in the [Usage Guide](USAGE.md).

### `build.sh` Options

-   `performance` selects `-O3` with GCC or Clang.
-   `debug` selects debug flags and takes precedence over `performance`.
-   `warnings` enables extra compiler warnings.
-   `tests` builds and runs the tests. See [Running Tests](TEST_SUITE.md#running-tests).
-   `clean` removes the specified build directory before building. It refuses
    anything that is neither empty nor has a `CMakeCache.txt`, and a folder with
    source code (files that Git tracks, or a `CMakeLists.txt` or `*.cpp` at any depth).
-   `--build-dir DIR` overrides `BUILD_DIR`, which defaults to `build`.
-   `-j N` or `--jobs N` overrides `JOBS`, which defaults to the detected CPU count.
-   The environment variable `CMAKE_GENERATOR` chooses the CMake generator, for example `Ninja`.

The script leaves performance, debug, extra warnings and tests off unless
requested. With GCC or Clang, the project adds `-O2 -g` when both performance
and debug are off.

```sh
# Performance build with tests
./build.sh performance tests

# Debug build with extra warnings
./build.sh debug warnings

# Clean build with custom directory
./build.sh clean --build-dir my-build

# Parallel build with 8 jobs
./build.sh -j 8
```

For more details, run `./build.sh --help`.

[↑ Back to top](#build-guide)

## Install

```sh
cmake --install build --prefix ~/.local
```

This copies the program to `bin/vglog-filter` below the prefix, here
`~/.local/bin/vglog-filter`, and nothing else. It runs without the build
directory. The default prefix is `/usr/local`, which needs root rights. For a
package, `DESTDIR` sets the staging folder as usual, and a build with
`-DBUILD_TESTING=OFF` leaves out the tests.

[↑ Back to top](#build-guide)

## Build Types

The script sets the project flags but no CMake build type. Without one, the
program goes directly in `bin/` of the build directory. With the build type
`Debug`, `Release`, `RelWithDebInfo` or `MinSizeRel`, CMake puts it in a
subdirectory of that name, such as `bin/Debug/`.

### Debug Build

```sh
./build.sh debug
```

With GCC or Clang, debug mode adds `-O0 -g -fno-omit-frame-pointer`.
Select the CMake `Debug` build type with this command.

```sh
cmake -S . -B build-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug -j4
```

The executable is `build-debug/bin/Debug/vglog-filter`.

[↑ Back to top](#build-guide)

### Release Build

```sh
./build.sh performance
```

With GCC or Clang, performance mode adds `-O3` and defines `NDEBUG`. It also
defines `_FORTIFY_SOURCE=2`, unless your compiler flags set this level. Native
CPU tuning is optional.

[↑ Back to top](#build-guide)

### Sanitized Builds

Use CMake directly to enable AddressSanitizer and UndefinedBehaviorSanitizer
together.

```sh
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=ON
cmake --build build-asan -j4
ctest --test-dir build-asan --output-on-failure
```

For GCC and Clang, CMake uses `-fsanitize=address,undefined` when compiling
and linking. The first report of either sanitizer ends the program with an
error, so the test that caused it fails.

[↑ Back to top](#build-guide)

## Advanced Build Options

### CMake Configuration Options

These are the defaults when running CMake directly in a fresh build directory.

| Option | Default | Effect |
|--------|---------|--------|
| `DEBUG_MODE` | ON for `CMAKE_BUILD_TYPE=Debug`, OFF otherwise | Enable debug flags. |
| `PERFORMANCE_BUILD` | OFF when `DEBUG_MODE` is ON, ON otherwise | Enable performance flags. |
| `WARNING_MODE` | ON | Enable extra warnings. |
| `BUILD_OUT_OF_SOURCE` | ON | Stop with an error if the build directory is the source directory. |
| `BUILD_TESTING` | ON | Build tests and register them with CTest. |
| `ENABLE_NATIVE_OPTIMIZATION` | OFF | Add `-march=native -mtune=native` in performance builds with GCC or Clang. |
| `ENABLE_SANITIZERS` | OFF | Enable address and undefined behavior checks in debug mode with GCC or Clang. |

CMake reports an error if both modes are ON. It warns about an option without
effect: `ENABLE_SANITIZERS` with `DEBUG_MODE` OFF, or
`ENABLE_NATIVE_OPTIMIZATION` with `PERFORMANCE_BUILD` OFF.

If CMake finds `ccache` or `sccache`, the compiler runs through it. An empty
`-DCMAKE_CXX_COMPILER_LAUNCHER=` turns this off, for example in a package build
that cannot write to the home folder.

```sh
cmake -S . -B build-advanced -DENABLE_NATIVE_OPTIMIZATION=ON
cmake --build build-advanced -j4
```

[↑ Back to top](#build-guide)

## Cross-Compilation

Cross-compilation allows you to build `vglog-filter` for a different target platform than the one you are building on (e.g., building a Linux executable on macOS). This typically involves using a CMake toolchain file.

**General Steps for Cross-Compilation:**

1.  **Install a cross-compiler toolchain** for your target platform.
2.  **Create a CMake toolchain file** (`toolchain.cmake`) that specifies the cross-compiler, target architecture, and sysroot.

    Example `toolchain.cmake` for ARM Linux:
    ```cmake
    set(CMAKE_SYSTEM_NAME Linux)
    set(CMAKE_SYSTEM_PROCESSOR arm)

    set(CMAKE_C_COMPILER arm-linux-gnueabihf-gcc)
    set(CMAKE_CXX_COMPILER arm-linux-gnueabihf-g++)

    set(CMAKE_SYSROOT /path/to/arm-linux-gnueabihf-sysroot)
    set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
    set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
    ```

3.  **Configure CMake with the toolchain file:**
    ```sh
    cmake -S . -B build-cross -DCMAKE_TOOLCHAIN_FILE=/path/to/toolchain.cmake -DPERFORMANCE_BUILD=ON
    cmake --build build-cross -j4
    ```

Cross-compilation can be complex and depends heavily on your specific target environment. Refer to CMake's official documentation on [toolchain files](https://cmake.org/cmake/help/latest/manual/cmake-toolchains.7.html) for more in-depth information.

[↑ Back to top](#build-guide)

## Troubleshooting Build Issues

-   Check the [prerequisites](#prerequisites) and the compiler and CMake versions.
-   If cached settings conflict, configure a fresh build directory.
-   If compilation runs out of memory, reduce the number of build jobs with `./build.sh -j 1`.
-   For sanitizer builds, check that the compiler's sanitizer libraries are installed.
-   If the build still fails, [open an issue](https://github.com/eserlxl/vglog-filter/issues)
    with the compiler version, CMake command and full error output.

[↑ Back to top](#build-guide)
