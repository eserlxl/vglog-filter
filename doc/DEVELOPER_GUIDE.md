# Developer Guide

This guide is for developers who contribute to `vglog-filter`. It covers the program version, the development workflow and what a new parser or report needs.

## Table of Contents

- [Build Options](#build-options)
- [Versioning System](#versioning-system)
- [Testing](#testing)
- [Development Workflow](#development-workflow)
- [Adding a Parser or a Report Format](#adding-a-parser-or-a-report-format)

## Build Options

See the [Build Guide](BUILD.md) for the prerequisites, the
[options of `build.sh`](BUILD.md#buildsh-options) and the
[CMake options](BUILD.md#cmake-configuration-options).

[↑ Back to top](#developer-guide)

## Versioning System

The version is stored in the `VERSION` file at the project root. CMake reads it
at configure time and compiles it into the program. Run `vglog-filter --version`
to print it.

A release changes `VERSION` and adds a section to [CHANGELOG.md](../CHANGELOG.md).
After the push it gets a signed tag `vX.Y.Z`. [aurgen](https://github.com/eserlxl/aurgen)
then makes the GitHub release (`aurgen --push-tag aur`) and updates the AUR package
(`aurgen --verify-build aur-deploy`).

[↑ Back to top](#developer-guide)

## Testing

See [Running Tests](TEST_SUITE.md#running-tests) for the test commands and
[Test Suite Structure](TEST_SUITE.md#test-suite-structure) for the test files
and scripts.

[↑ Back to top](#developer-guide)

## Development Workflow

### 1. Setup Your Development Environment

Install the [prerequisites](BUILD.md#prerequisites). Fork the repository on GitHub and clone your fork. Without a fork you cannot push your branch.

### 2. Build and Test Locally

[Building with Tests](TEST_SUITE.md#building-with-tests) shows how to do both with one command. Do it once before you change anything.

### 3. Change the Code

Work on a branch of your own:

```sh
git switch -c your-feature-branch
```

- Follow the style of the code around your change. After a build in `build/`,
  `clang-tidy -p build src/NAME.cpp` checks a file with the settings in `.clang-tidy`.
  Older code has warnings too, so look at those for your lines.
- Check shell scripts with the command under [Development](../README.md#development).
- [Add a test](TEST_SUITE.md#writing-new-tests) for every change of behavior, and run
  all tests before you commit.
- Update the guides and the help text in `src/options.cpp` when an option changes.

### 4. Commit Your Changes

When committing, ensure your commit messages adhere to the [Conventional Commits](https://www.conventionalcommits.org/) specification.

```sh
git add .
git commit -m "feat: add new feature for X functionality"
# Example: "fix(cli): resolve issue with -s option parsing"
```

`git add .` leaves out what `.gitignore` names, for example `*.log`, `*.txt`,
`*.json`, `*.xml` and `*.csv` files in the top folder.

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

[↑ Back to top](#developer-guide)

## Adding a Parser or a Report Format

New source files belong to the list of `vglog-filter-lib` in `CMakeLists.txt`.
A new option is one row of `OPTIONS` in `src/cli_parser.cpp`. It sets a field of
`Options` in `include/options.h` or of `FilterConfig` in `include/filter_config.h`.
For a key in the config file, name the field in `visitSettings()` in
`src/config_loader.cpp`. The option also belongs to the help text in
`src/options.cpp` and to the [Usage Guide](USAGE.md#command-line-options). See
[Writing New Tests](TEST_SUITE.md#writing-new-tests) for the tests.

A parser implements `IParser` from `include/parsers/i_parser.h`. It also needs:

- a value in `SanitizerType` in `include/options.h` and its name in the table
  below it, which `--sanitizer` and the config file read
- a constant object in `src/log_processor.cpp` and rules in `selectParser()`
  for `--sanitizer` and automatic detection. In automatic mode, `processInput()`
  starts each input with Valgrind. `processLine()` ends open blocks before
  switching parsers and collects the lines that count. `finalizeResult()` passes
  text that is no error to `writeRaw()`, which a writer may ignore.
- the names of its own runtime functions in `isToolInternal()` and its headlines
  in `getSeverity()`, both in `src/log_entry.cpp`. An entry of unknown severity
  counts as text, not as an error.

A report format implements `ILogWriter` from `include/ilog_writer.h`. Only
`writeEntry()` is required. Keep the `OutputFile` returned by `openOutputFile()`
as a member. It handles `.gz` and `.zst` compression and checks the final flush
for write errors. Use a destructor only for final content such as closing HTML
tags. To support the new format, add

- a member for its file name in `Options` in `include/options.h` and an option
  in `src/cli_parser.cpp`
- a line in `addReports()` in `src/main.cpp` if `--diff` also writes the report,
  or in `processInputFiles()` for normal runs only
- its option in the condition `signatures` in `processInputFiles()` if it uses
  the signatures or the counts of the statistics by signature. They stay empty
  otherwise.
- `writeDiffSummary()` and `writeHeading()` for reports that support `--diff`.
  The headings tell the new errors from the fixed ones.
- its file name in the list of `check_output_paths()` in `src/main.cpp`. If it
  is missing there, the report can overwrite the log that it is made from.

[↑ Back to top](#developer-guide)
