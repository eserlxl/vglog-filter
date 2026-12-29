# vglog-filter

[![Test](https://github.com/eserlxl/vglog-filter/actions/workflows/test.yml/badge.svg)](https://github.com/eserlxl/vglog-filter/actions/workflows/test.yml)
[![Comprehensive Test](https://github.com/eserlxl/vglog-filter/actions/workflows/comprehensive-test.yml/badge.svg)](https://github.com/eserlxl/vglog-filter/actions/workflows/comprehensive-test.yml)
[![Cross-Platform](https://github.com/eserlxl/vglog-filter/actions/workflows/cross-platform.yml/badge.svg)](https://github.com/eserlxl/vglog-filter/actions/workflows/cross-platform.yml)
[![CodeQL](https://github.com/eserlxl/vglog-filter/actions/workflows/codeql.yml/badge.svg)](https://github.com/eserlxl/vglog-filter/actions/workflows/codeql.yml)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](https://www.gnu.org/licenses/gpl-3.0)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-blue.svg)](https://isocpp.org/std/status)
[![Conventional Commits](https://img.shields.io/badge/Conventional%20Commits-1.0.0-%23FE5196?logo=conventionalcommits&logoColor=white)](https://conventionalcommits.org)

**vglog-filter** filters Valgrind, AddressSanitizer and LeakSanitizer logs.
It reads files or standard input and writes text to standard output by default.

## Table of Contents

- [Quick Start](#quick-start)
- [Install](#install)
- [Usage](#usage)
- [Documentation](#documentation)
- [Development](#development)
- [License](#license)

## Quick Start

The examples assume that the [installed](#install) `vglog-filter` is on your
`PATH`. Logs and the output file of `-o` need a relative path without `..`. See
[which names work](doc/USAGE.md#input-and-output).

```bash
# Generate a raw Valgrind log
valgrind --leak-check=full ./your_program 2> raw.log

# Filter the log and save to a new file
vglog-filter raw.log > filtered.log
```

By default, `vglog-filter` skips everything through the last line containing
`Successfully downloaded debug` in each input. With no marker, it processes
the whole input. Use `-k` to keep the whole input even when a marker is present.

[↑ Back to top](#vglog-filter)

## Install

Linux, a C++23 compiler such as GCC 13 and CMake 3.20 are needed.

```bash
git clone https://github.com/eserlxl/vglog-filter.git
cd vglog-filter
./build.sh
cmake --install build --prefix ~/.local
```

This makes `~/.local/bin/vglog-filter`. The [Build Guide](doc/BUILD.md) has the
packages for some systems and other kinds of builds.

[↑ Back to top](#vglog-filter)

## Usage

### Piping from Valgrind

By default, entries from a pipe appear at the end of the input because a
later marker can discard earlier entries. Use `-k` to show entries as they
arrive. The compatibility option `-s` has no effect.

```bash
valgrind --leak-check=full ./your_program 2>&1 | vglog-filter -k
```

### Removing duplicates

`--unique` removes duplicate errors. Without it, normal output shows all
matching entries, including duplicates. Errors of the same kind in the same
function of your program are duplicates. In sanitizer reports they must also be
at the same line, and at the same column if the report gives one. Use `-d` to
compare more frames. See [Error signatures](doc/USAGE.md#error-signatures).

```bash
# Keep the first error for each signature
vglog-filter --unique raw.log

# Compare three stack frames when removing duplicates
vglog-filter --unique -d 3 raw.log
```

### Filtering and reports

```bash
# Start after the last custom marker and show progress
vglog-filter -m "Test started" -p raw.log > filtered.log

# Write invalid reads as JSON and save an HTML report
vglog-filter --include-type "Invalid read" --json --html-report errors.html raw.log
```

Only text output includes the Valgrind banner and summaries. JSON and other
reports list only the errors; HTML and Markdown add the number of lines read,
errors, unique errors and filtered errors at the end. See the [command-line options](doc/USAGE.md#command-line-options)
and [config file](doc/USAGE.md#config-file) for defaults and examples.

[↑ Back to top](#vglog-filter)

## Documentation

| Guide | Contents |
|-------|----------|
| **For users** | |
| [Usage Guide](doc/USAGE.md) | Inputs, options, filters, reports, config file and exit codes |
| [Advanced Usage](doc/ADVANCED.md) | Suppression rules, troubleshooting and error messages |
| [FAQ](doc/FAQ.md) | Short answers |
| [Build Guide](doc/BUILD.md) | Requirements, build types and options, installation |
| **For maintainers** | |
| [Contributing Guide](.github/CONTRIBUTING.md) | From the fork to the pull request |
| [Developer Guide](doc/DEVELOPER_GUIDE.md) | Versions, code style, new parsers and reports |
| [Test Suite Guide](doc/TEST_SUITE.md) | Test runners, test programs and workflows |
| [MemorySanitizer Limitations](doc/MSAN_LIMITATIONS.md) | Builds for MemorySanitizer |
| [Security Policy](.github/SECURITY.md) | How to report a vulnerability |

[↑ Back to top](#vglog-filter)

## Development

These checks should pass before a [pull request](.github/CONTRIBUTING.md).

```bash
# Debug build with extra warnings, all tests
./build.sh tests debug warnings

# C++ tests with address and undefined behavior checks, then the workflow scripts
./run_tests.sh

# Shell scripts
shellcheck -x build.sh run_tests.sh cleanup_tests.sh test/*.sh test-workflows/*.sh
```

[↑ Back to top](#vglog-filter)

## License

This project is licensed under the GNU General Public License v3.0 or later - see the [LICENSE](LICENSE) file for details.

[↑ Back to top](#vglog-filter)
