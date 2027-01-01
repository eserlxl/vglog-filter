# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [11.0.2] - 2027-01-01

### Fixed

- Errors of Rust programs stand at the line of the program. Until now they stood in
  the standard library, such as `alloc.rs:158` for every leak, and two leaks in
  different functions were one error with `--unique` and `--diff`. The signature
  keeps the type in front of a function: `<app::Parser>::new`, not `<T>::new`.
  In an optimized program of a compiler until 2025 a few errors stand at the line
  that calls the function instead.
- `--diff` no longer calls every error new when the two programs were built in
  different folders without debug information. The signature has only the name of
  the program or library, not its folder.
- Ctrl+C in the moment in which `gzip` or `zstd` starts no longer leaves an empty or
  damaged report, and a reload with `SIGHUP` no longer cuts a compressed input.
- `.gz` and `.zst` files also work when the program that starts `vglog-filter`
  ignores `SIGCHLD`.

### Changed

- The guide says which filters count as one category, which value of a repeated
  option counts, and what two compared runs must have in common.

## [11.0.1] - 2026-12-30

### Fixed

- After Ctrl+C a `.gz` or `.zst` report is complete also on Debian, Ubuntu and
  other systems where `/bin/sh` is dash. In 11.0.0 the report was lost there.

### Changed

- The AUR package names `gzip` and `zstd` as optional packages. The program needs
  them for `.gz` and `.zst` files.

## [11.0.0] - 2026-12-30

The first release since 10.5.0 of August 2025. The changes are those since the
tag `v10.5.10`.

### Upgrade notes

The text output and some options behave differently:

- A log without the marker line is read in full. 10.5.10 printed almost nothing
  for such a log unless `-k` was given. The same holds for a log without the text
  of `-m`.
- Duplicates stay in the output. Remove them with `--unique`.
- `==PID==` stays in front of the lines.
- `-p` also writes its progress when standard error goes to a file, and `-M`
  prints the final statistics as well.
- `-s` is accepted but has no effect.
- A folder as input is an error with exit code 1. Empty standard input gives a
  warning and exit code 0 at once.
- An unknown option gives a short message instead of the whole help. Long options
  need two dashes, and `--st`, `--str`, `--d`, `--mar` and `--h` are ambiguous now.
- A build needs a C++23 compiler such as GCC 13, and CMake 3.20.

### Added

- AddressSanitizer and LeakSanitizer logs are read as well as Valgrind logs
  (`--sanitizer`).
- Several inputs in one run, and input from `tcp://HOST:PORT`.
- Filters by error type, function, stack, source, process, thread, time and
  severity, and Valgrind suppression files.
- JSON output (`--json`, `--json-array`, `--detailed-json`), an output file with
  rotation (`-o`, `--rotate-size-mb`), colors, source lines (`--context`) and
  annotations for GitHub Actions.
- HTML, Markdown, CSV and YAML reports, compressed when the name ends in `.gz` or
  `.zst`, and statistics as JSON.
- `--diff FILE` compares a log with a baseline. With `--fail-on-new` the exit code
  is 2 when there are new errors.
- Settings from a JSON file (`--config`). `--dump-config` writes one.

The [Usage Guide](https://github.com/eserlxl/vglog-filter/blob/v11.0.0/doc/USAGE.md)
describes all options.

[11.0.1]: https://github.com/eserlxl/vglog-filter/compare/v11.0.0...v11.0.1
[11.0.0]: https://github.com/eserlxl/vglog-filter/compare/v10.5.10...v11.0.0
