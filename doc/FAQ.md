# Frequently Asked Questions (FAQ)

## Usage and Options

### Which logs can I read?

Logs of Valgrind, AddressSanitizer and LeakSanitizer. See
[Input and Output](USAGE.md#input-and-output) for files, pipes and TCP.

### Why does a pipe show nothing until the program finishes?

See [Input and Output](USAGE.md#input-and-output) for how the last marker
affects a pipe and how to display entries as they arrive.

### How do I remove repeated errors?

See [Filters](USAGE.md#filters) for duplicate removal and
[Error signatures](USAGE.md#error-signatures) for choosing the stack depth.

### How can I reuse filters across runs?

See [Config File](USAGE.md#config-file) for saving settings and reloading
filters, and [Custom Filtering Rules](ADVANCED.md#custom-filtering-rules)
for a Memcheck suppression example.

### How can I track a long run?

See [Other options](USAGE.md#other) for progress and memory usage and
[Reports](USAGE.md#reports) for saving statistics.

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
