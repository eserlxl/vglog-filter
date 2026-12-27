# Frequently Asked Questions (FAQ)

## Usage and Options

### Which logs can I read?

Logs of Valgrind, AddressSanitizer and LeakSanitizer. See
[Input and Output](USAGE.md#input-and-output) for files, pipes and TCP.

## Troubleshooting

### Why was a file path refused?

Check the [path rules](USAGE.md#input-and-output). Run the command from
the directory containing your logs and check that the files are readable.
For output, check that the destination directory exists and is writable.

### Why does a successful run produce no errors?

Check that the log contains errors after the last marker and that the
[filters](USAGE.md#filters) match them. See [Exit Codes](USAGE.md#exit-codes)
for empty input, read failures and interruptions.

### What does an invalid argument message mean?

See [Error Messages and Their Meanings](ADVANCED.md#error-messages-and-their-meanings)
and the [command-line options](USAGE.md#command-line-options).

## Building and Testing

### How do I build and run tests?

See the [Build Guide](BUILD.md) for prerequisites and build options.
The [Test Suite Guide](TEST_SUITE.md) covers running tests.

### Which version am I running?

Run `vglog-filter --version`. CMake reads the version from `VERSION` when
it configures the build.

## Contributing and Support

### How do I report bugs or request features?

[Open an issue](https://github.com/eserlxl/vglog-filter/issues). For a bug,
include the command, a sample log, the expected and actual output, your
operating system and the program version. Report security problems privately,
as described in the [Security Policy](../.github/SECURITY.md).

See the [Developer Guide](DEVELOPER_GUIDE.md) and
[Contributing Guidelines](../.github/CONTRIBUTING.md) for development.

### What license is used for `vglog-filter`?

The GNU General Public License, [version 3.0](../LICENSE) or later.
