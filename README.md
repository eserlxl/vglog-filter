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
- [Usage](#usage)
- [Documentation](#documentation)
- [Contributing](#contributing)
- [License](#license)

## Quick Start

Follow the [Build Guide](doc/BUILD.md) to build the program. The examples
assume `vglog-filter` is on your `PATH`. Logs and the output file of `-o` need
a relative path without `..`. See [which names work](doc/USAGE.md#input-and-output).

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
on the same line. Use `-d` to compare more frames. See
[Error signatures](doc/USAGE.md#error-signatures).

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

- [Build Guide](doc/BUILD.md) - Detailed build instructions and configuration options
- [Usage Guide](doc/USAGE.md) - Complete usage documentation with examples
- [Developer Guide](doc/DEVELOPER_GUIDE.md) - Information for contributors
- [Test Suite Guide](doc/TEST_SUITE.md) - Testing framework and test execution
- [FAQ](doc/FAQ.md) - Frequently asked questions and troubleshooting
- [Advanced Features](doc/ADVANCED.md) - Advanced usage and configuration options

[↑ Back to top](#vglog-filter)

## Contributing

See the [Contributing Guide](.github/CONTRIBUTING.md) for code style, testing
and pull requests.

[↑ Back to top](#vglog-filter)

## License

This project is licensed under the GNU General Public License v3.0 or later - see the [LICENSE](LICENSE) file for details.

[↑ Back to top](#vglog-filter)
