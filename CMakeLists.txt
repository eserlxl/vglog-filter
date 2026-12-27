# Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file is part of vglog-filter and is licensed under
# the GNU General Public License v3.0 or later.
# See the LICENSE file in the project root for details.

cmake_minimum_required(VERSION 3.20)

# Read version from file before project declaration
file(READ "${CMAKE_SOURCE_DIR}/VERSION" VGLOG_FILTER_VERSION_STRING)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/VERSION")
string(STRIP "${VGLOG_FILTER_VERSION_STRING}" VGLOG_FILTER_VERSION_STRING)

# ---- Project -----------------------------------------------------------------
project(vglog-filter VERSION ${VGLOG_FILTER_VERSION_STRING}
  DESCRIPTION "A minimal, fast log filter"
  LANGUAGES CXX)

# BUILD-001-A1: Add out-of-source build support
# Prevent accidental in-source builds which can pollute the source directory
option(BUILD_OUT_OF_SOURCE "Require out-of-source builds (recommended)" ON)

if (BUILD_OUT_OF_SOURCE)
    # Check if build directory is the same as source directory
    get_filename_component(CMAKE_SOURCE_DIR_ABS "${CMAKE_SOURCE_DIR}" ABSOLUTE)
    get_filename_component(CMAKE_BINARY_DIR_ABS "${CMAKE_BINARY_DIR}" ABSOLUTE)

    if (CMAKE_SOURCE_DIR_ABS STREQUAL CMAKE_BINARY_DIR_ABS)
        message(FATAL_ERROR
                "In-source builds are not allowed when BUILD_OUT_OF_SOURCE is ON.\n"
                "Please create a separate build directory and run cmake from there.\n"
                "Example:\n"
                "  mkdir build\n"
                "  cd build\n"
                "  cmake ..\n"
                "\n"
                "To disable this check, set BUILD_OUT_OF_SOURCE to OFF:\n"
                "  cmake -DBUILD_OUT_OF_SOURCE=OFF .\n"
                "\n"
                "However, out-of-source builds are strongly recommended for safety.")
    endif ()
endif ()

# C++ standard (no compiler extensions)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Enable compile commands export for IDE integration
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Set verbose makefile
set(CMAKE_VERBOSE_MAKEFILE ON)

# ---- Tooling (ccache / sccache) --------------------------------------------
if (NOT CMAKE_CXX_COMPILER_LAUNCHER)
    find_program(CCACHE_PROGRAM ccache)
    if (CCACHE_PROGRAM)
        message(STATUS "Using ccache: ${CCACHE_PROGRAM}")
        set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
    else ()
        find_program(SCCACHE_PROGRAM sccache)
        if (SCCACHE_PROGRAM)
            message(STATUS "Using sccache: ${SCCACHE_PROGRAM}")
            set(CMAKE_CXX_COMPILER_LAUNCHER ${SCCACHE_PROGRAM})
        endif ()
    endif ()
endif ()

# Put built binaries under <build>/bin (and per-config subdirs for multi-config generators)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
foreach(cfg IN ITEMS Debug Release RelWithDebInfo MinSizeRel)
  string(TOUPPER "${cfg}" CFG_UP)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${CFG_UP} "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${cfg}")
endforeach()

# ---- Options -----------------------------------------------------------------
string(TOUPPER "${CMAKE_BUILD_TYPE}" BUILD_TYPE_UPPER)
set(DEBUG_MODE_DEFAULT OFF)
if (BUILD_TYPE_UPPER STREQUAL "DEBUG")
  set(DEBUG_MODE_DEFAULT ON)
endif ()
option(DEBUG_MODE                 "Enable debug build flags"                         ${DEBUG_MODE_DEFAULT})

set(PERFORMANCE_BUILD_DEFAULT ON)
if (DEBUG_MODE)
  set(PERFORMANCE_BUILD_DEFAULT OFF)
endif ()
option(PERFORMANCE_BUILD          "Enable performance-optimized flags"               ${PERFORMANCE_BUILD_DEFAULT})
option(WARNING_MODE               "Enable extra warnings"                            ON)

# Consume the legacy option so future runs can set BUILD_TESTING directly.
if (DEFINED BUILD_TESTS)
  set(BUILD_TESTING "${BUILD_TESTS}" CACHE BOOL "Build tests and enable CTest" FORCE)
  unset(BUILD_TESTS CACHE)
endif()

option(BUILD_TESTING              "Build tests and enable CTest"                     ON)  # Standard CMake option name
option(ENABLE_NATIVE_OPTIMIZATION "Use -march=native/-mtune=native in performance"   OFF)
option(ENABLE_SANITIZERS          "Enable Address/Undefined sanitizers in debug"     OFF)

# Mutually exclusive modes sanity check
if(DEBUG_MODE AND PERFORMANCE_BUILD)
  message(FATAL_ERROR "DEBUG_MODE and PERFORMANCE_BUILD cannot both be ON.")
endif()

if (ENABLE_SANITIZERS AND NOT DEBUG_MODE)
  message(WARNING "ENABLE_SANITIZERS has no effect when DEBUG_MODE is OFF.")
endif ()
if (ENABLE_NATIVE_OPTIMIZATION AND NOT PERFORMANCE_BUILD)
  message(WARNING "ENABLE_NATIVE_OPTIMIZATION has no effect when PERFORMANCE_BUILD is OFF.")
endif ()

# ---- Helper interface targets ------------------------------------------------
# project_options: optimization/sanitizer/defines that apply to all targets
add_library(project_options INTERFACE)
target_include_directories(project_options INTERFACE "${CMAKE_SOURCE_DIR}/include")
target_compile_definitions(project_options INTERFACE
    VGLOG_FILTER_VERSION="${VGLOG_FILTER_VERSION_STRING}"
)

# project_warnings: warning levels per compiler
add_library(project_warnings INTERFACE)

if (WARNING_MODE)
  if (MSVC)
    target_compile_options(project_warnings INTERFACE
      /W4
      /permissive-)
  else()
    target_compile_options(project_warnings INTERFACE
      -Wall
      -Wextra
      -Wpedantic
      -Wconversion
      -Wshadow
      -Wnon-virtual-dtor
      -Wold-style-cast
      -Woverloaded-virtual
      -Wnull-dereference
      -Wformat=2
      -Wimplicit-fallthrough)
  endif()
endif()

# Optimization / Debug / Sanitizer flags
if (MSVC)
  if (DEBUG_MODE)
    target_compile_options(project_options INTERFACE /Od /Z7)
  elseif (PERFORMANCE_BUILD)
    target_compile_options(project_options INTERFACE /O2)
    target_compile_definitions(project_options INTERFACE NDEBUG)
  else()
    target_compile_options(project_options INTERFACE /O2 /Z7)
  endif()
else()
  if (DEBUG_MODE)
    target_compile_options(project_options INTERFACE -O0 -g -fno-omit-frame-pointer)
    if (ENABLE_SANITIZERS)
      target_compile_options(project_options INTERFACE -fsanitize=address,undefined -fno-sanitize-recover=undefined)
      target_link_options(project_options INTERFACE -fsanitize=address,undefined)
    endif()
  elseif (PERFORMANCE_BUILD)
    target_compile_options(project_options INTERFACE -O3)
    if (ENABLE_NATIVE_OPTIMIZATION)
      target_compile_options(project_options INTERFACE -march=native -mtune=native)
    endif()
    target_compile_definitions(project_options INTERFACE NDEBUG _FORTIFY_SOURCE=2)
  else()
    # Reasonable default when neither mode is explicitly chosen
    target_compile_options(project_options INTERFACE -O2 -g)
    target_compile_definitions(project_options INTERFACE _FORTIFY_SOURCE=2)
  endif()
endif()

# ---- Library ---------------------------------------------------------------
add_library(vglog-filter-lib STATIC
  src/options.cpp
  src/file_utils.cpp
  src/json_utils.cpp
  src/json/json_parser.cpp
  src/json/simple_json_builder.cpp
  src/log_processor.cpp
  src/log_entry.cpp
  src/log_filter.cpp
  src/path_validation.cpp
  src/canonicalization.cpp
  src/log_parser.cpp
  src/log_writer.cpp
  src/cli_parser.cpp
  src/source_loader.cpp
  src/config_loader.cpp
  src/time_utils.cpp
  src/signal_handler.cpp
  src/stats_printer.cpp
  src/html_log_writer.cpp
  src/store_log_writer.cpp
  src/diff_engine.cpp
  src/parsers/valgrind_parser.cpp
  src/parsers/asan_parser.cpp
  src/markdown_log_writer.cpp
  src/csv_log_writer.cpp
  src/yaml_log_writer.cpp
  src/parsers/suppression_parser.cpp
  src/socket_utils.cpp
)

target_link_libraries(vglog-filter-lib PUBLIC project_options project_warnings)

# ---- Main executable ---------------------------------------------------------
add_executable(vglog-filter src/main.cpp)
target_link_libraries(vglog-filter PRIVATE vglog-filter-lib)
install(TARGETS vglog-filter)

if (NOT MSVC)
    foreach(target IN ITEMS vglog-filter-lib vglog-filter)
        target_compile_options(${target} PRIVATE -fstack-protector-strong -Wformat=2)
    endforeach()

    # Platform-specific linker options for security hardening (Linux only)
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        include(CheckLinkerFlag)
        check_linker_flag(CXX "-Wl,-z,relro,-z,now" LINKER_SUPPORTS_RELRO)
        if (LINKER_SUPPORTS_RELRO)
            target_link_options(vglog-filter PRIVATE -Wl,-z,relro,-z,now)
        endif ()

        # Link only needed libraries
        check_linker_flag(CXX "-Wl,--as-needed" LINKER_SUPPORTS_AS_NEEDED)
        if (LINKER_SUPPORTS_AS_NEEDED)
            target_link_options(vglog-filter PRIVATE -Wl,--as-needed)
        endif ()
    endif ()
endif ()

# ---- Tests (CTest) -----------------------------------------------------------
# Regenerate the CTest file even when tests are turned off in an existing build.
enable_testing()

if (BUILD_TESTING)
  include(CTest)

  # Builds and runs all tests
  add_custom_target(run-tests
    COMMAND "${CMAKE_CTEST_COMMAND}" -C "$<CONFIG>" --output-on-failure
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    COMMENT "Running all tests via CTest"
    VERBATIM)

  foreach(name IN ITEMS
    test_canonicalization test_basic test_integration test_comprehensive
    test_edge_cases test_memory_leaks test_path_validation test_regex_patterns
    test_cli_options test_edge_utf8_perm test_structured_filter
    test_rotation_strict test_log_parser test_log_writer
    test_new_features_iter1 test_new_features_iter1_v2 test_cli_invocations
    test_features_iter2 test_features_iter3 test_features_iter4 test_json_modes
    test_parsers_feature test_parallel_consistency test_json_parser
    test_config_loading test_config_regex test_context_loading
    test_features_iter2_refactor test_writers_iter1 test_diff_json
    test_features_iter1_audit test_features_iter1_new test_features_iter1_redux
    test_features_iter2_json test_features_iter2_loader test_compression_html
    test_diff_engine test_markdown_writer
    test_suppression_parser test_json_writer)
    set(srcpath "test/${name}.cpp")
    add_executable(${name} "${srcpath}")
    target_link_libraries(${name} PRIVATE vglog-filter-lib)
    # Tests rely on assert() in every build type, even when project_options sets NDEBUG.
    target_compile_options(${name} PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    add_test(NAME ${name} COMMAND ${name})
    add_dependencies(run-tests ${name})
    message(STATUS "Test target '${name}' added (${srcpath})")
  endforeach()
  add_dependencies(test_cli_invocations vglog-filter)
endif()

# ---- Clean Targets -----------------------------------------------------------
# Build products only; the configuration stays.
add_custom_target(clean-build
        COMMAND ${CMAKE_COMMAND} --build "${CMAKE_BINARY_DIR}" --target clean
        COMMENT "Clean build artifacts (keeps CMake cache)"
        VERBATIM
)

# The files of CMake as well; the folder has to be configured again afterwards.
add_custom_target(clean-all
        COMMAND ${CMAKE_COMMAND} --build "${CMAKE_BINARY_DIR}" --target clean
        COMMAND ${CMAKE_COMMAND} -E remove_directory CMakeFiles Testing bin
        COMMAND ${CMAKE_COMMAND} -E rm -f CMakeCache.txt cmake_install.cmake compile_commands.json CTestTestfile.cmake
                DartConfiguration.tcl install_manifest.txt Makefile build.ninja rules.ninja .ninja_deps .ninja_log
        COMMAND ${CMAKE_COMMAND} -E echo "In CLion, reload the CMake project now, because CMakeCache.txt is gone."
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
        COMMENT "Clean all CMake-generated files, cache, and build artifacts (full clean)"
        VERBATIM
)

message(STATUS "Clean targets available:")
message(STATUS "  - clean-build: Clean build artifacts only (keeps CMake cache)")
message(STATUS "  - clean-all: Remove all CMake-generated files, cache, and build artifacts")
message(STATUS "    Note: After 'clean-all', CLion users must reload CMake project")
message(STATUS "  Usage: cmake --build . --target <target-name>")

# ---- Summary -----------------------------------------------------------------
message(STATUS "========== Build Configuration ==========")
message(STATUS "CMAKE_CXX_COMPILER       : ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "CMAKE_BUILD_TYPE         : ${CMAKE_BUILD_TYPE}")
message(STATUS "DEBUG_MODE               : ${DEBUG_MODE}")
message(STATUS "PERFORMANCE_BUILD        : ${PERFORMANCE_BUILD}")
message(STATUS "WARNING_MODE             : ${WARNING_MODE}")
message(STATUS "BUILD_TESTING            : ${BUILD_TESTING}")
message(STATUS "ENABLE_NATIVE_OPTIMIZATION: ${ENABLE_NATIVE_OPTIMIZATION}")
message(STATUS "ENABLE_SANITIZERS        : ${ENABLE_SANITIZERS}")
get_target_property(_ipo vglog-filter INTERPROCEDURAL_OPTIMIZATION)
message(STATUS "IPO/LTO (vglog-filter)   : ${_ipo}")
message(STATUS "Runtime output directory : ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
message(STATUS "========================================")
