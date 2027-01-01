# Usage Guide: vglog-filter

`vglog-filter` reads the text that Valgrind, AddressSanitizer and LeakSanitizer
print. It reads neither Valgrind's XML output (`--xml=yes`) nor its own JSON
reports. It warns once when a log holds a report of another sanitizer, such as
ThreadSanitizer, MemorySanitizer or UndefinedBehaviorSanitizer.
See the [Build Guide](BUILD.md) for installation.

## Table of Contents

- [Basic Usage](#basic-usage)
- [Input and Output](#input-and-output)
- [Command-Line Options](#command-line-options)
  - [Input](#input)
  - [Filters](#filters)
  - [Output](#output)
  - [Reports](#reports)
  - [Other](#other)
- [Config File](#config-file)
- [Exit Codes](#exit-codes)

## Basic Usage

Use `vglog-filter [options] [input ...]`. The examples assume that `vglog-filter`
is on your `PATH`.

```bash
# Filter a log and save the result
vglog-filter raw.log > filtered.log

# Read two logs in order
vglog-filter first.log second.log

# Show entries as they arrive from Valgrind
valgrind ./your_program 2>&1 | vglog-filter -k

# Read the report of a program built with -g -fsanitize=address
./your_program 2>&1 | vglog-filter -k
```

With `>`, the shell empties the file before `vglog-filter` starts. If that file
is also the log, the log is lost. When the names are alike, use
`-o filtered.log`: the program [refuses an output](#input-and-output) that is
also an input.

By default, each input starts after the last line containing
`Successfully downloaded debug`. If there is no marker, the program processes
the entire input. Use `-k` to keep everything above the marker too.

The default output shows all matching entries, including duplicates.
See [Filters](#filters) to remove duplicates or change how errors are compared.

## Input and Output

The program checks the names of these files:

- logs, also compressed ones, but not `tcp://` addresses
- the baseline of `--diff`
- the pattern files of `--include-type-file`, `--exclude-type-file`,
  `--include-function-file` and `--exclude-function-file`
- the main output of `-o`
- the statistics file of `--stats-json` or `statsFile`

Such a name must be a relative path. It must not start with `/` or a drive such
as `C:/`, contain `..` anywhere, or contain one of these characters:

```text
` $ ( ) { } [ ] | & ; < > " ' \
```

Blanks are allowed. Quotes in the shell do not make a refused character valid.
Rename the log, or let the shell open it: `vglog-filter < 'run (1).log'`.

The files of `--config`, `--dump-config`, `--suppressions`, `--html-report`,
`--markdown-report`, `--csv-output` and `--yaml-output` may have any path. No
output can be named `-`. Without `-o`, the main output goes to standard output.

The main output, reports and statistics file must use separate files. None may
overwrite a log or the baseline, even through a link. The same rules apply to
rotation backups and to a file into which the shell redirects standard output,
also with `>>`. Only a comparison may be appended to one of its logs.
A config dump must be separate from all of these files.
Devices such as `/dev/null` and pipes are excepted.

A line may have up to 1 MiB and an entry up to 10 MiB. If the program processes
a larger one, it ends that input with an error, with or without `--strict`.

- Omit the input or use `-` to read standard input. The program waits for it
  without a time limit. If you omit it on a terminal, no output may overwrite an
  existing file.
- Files ending in `.gz` or `.zst` require the `gzip` or `zstd` program respectively.
- `tcp://HOST:PORT` reads from a TCP server until it closes the connection.
  Put IPv6 addresses in brackets. The connection is unencrypted.

The program scans a seekable file for its last marker before processing entries.
For standard input, named pipes, compressed files and TCP, it holds entries after
the most recent marker until the input ends. A later marker discards those entries.
Use `-k` to skip the scan or avoid buffering for trimming.

Text goes to standard output by default. Only text output includes the Valgrind
banner and summaries. JSON and the other reports list only the errors; HTML and
Markdown add the number of lines read (without those in front of the marker),
errors, unique errors and filtered errors at the end.
Text in front of `==PID==` is dropped, such as output of the program that ends
without a newline, the `3: ` of `ctest -V` or the time stamps of a CI log. Most
lines of a sanitizer report have no such mark. What stands in front of the
headline is dropped from them as well.
Only the process number tells mixed reports apart. Most lines of a sanitizer report
have none, so it has to stand in one piece and not inside another entry. In
`docker compose logs`, the programs of two services can both be process 1, so save
and filter the log of each service on its own.

A PID-prefixed blank line or the `ERROR SUMMARY` line ends a Valgrind entry for
that process. Helgrind describes a race or a wrong lock order in several
paragraphs, which form one entry. An entry begins with its headline, so the locks
that Helgrind names above a race follow behind it. A paragraph such as
`Thread #2 was created` is text and no error.
Each leak of a LeakSanitizer report is an error of its own. So is each open
descriptor that `--track-fds=yes` reports with the place where it was opened; one
that is `<inherited from parent>` stays text. A signal that ends the program is an
error of its own too (`Process terminating with default action of signal 11`),
although the `ERROR SUMMARY` of Valgrind does not count it. The `SUMMARY` line of
the leaks and the list of objects that `LSAN_OPTIONS=report_objects=1` adds below
each stack are left out.

## Command-Line Options

Put the example arguments between `vglog-filter` and `raw.log`.
For instance, `vglog-filter -p raw.log` shows progress. Help, version and
config dumps need no input. Defaults assume no config file.
The value of an option must not be empty.

### Input

| Example arguments | Short form | Purpose | Default |
|---|---|---|---|
| `--keep-debug-info` | `-k` | Keep the whole input and process entries as they arrive. | Trim through the last marker. |
| `--marker 'Test started'` | `-m TEXT` | Start after the last line containing the marker. | `Successfully downloaded debug` |
| `--sanitizer valgrind` |  | Select a parser (`auto`, `valgrind` or `asan`). | `auto` per report |
| `--strict` |  | End an input with an error if a recognised Valgrind entry has no type or no process number other than 0. Sanitizer reports need the number too. Lines that belong to no report are ignored. | Off |
| `--stream` | `-s` | Accepted for compatibility. It has no effect. | Off |

Repeat `-m` to match any of several markers. Each command-line marker must
contain 1 to 1024 bytes. Matching is case-sensitive.
The automatic parser can read Valgrind and sanitizer reports in the same input.

### Filters

| Example arguments | Short form | Purpose | Default |
|---|---|---|---|
| `--unique` |  | Remove duplicates. Keep one error per [signature](#error-signatures). | Show all entries, including duplicates. |
| `--depth 3 --unique` | `-d N` | Use `N` stack frames per [signature](#error-signatures). | `1` |
| `--include-type 'Invalid read'` |  | Keep entries whose error type contains `TEXT`. | All types |
| `--exclude-type 'still reachable'` | `-e TEXT` | Drop entries whose error type contains `TEXT`. | None excluded |
| `--include-type-rx '^Invalid'` |  | Keep entries whose error type matches `REGEX`. | All types |
| `--exclude-type-rx 'lost in loss record'` |  | Drop entries whose error type matches `REGEX`. | None excluded |
| `--include-type-file types.txt` |  | Read error type substrings to keep from `FILE`. | No file |
| `--exclude-type-file types.txt` |  | Read error type substrings to drop from `FILE`. | No file |
| `--include-function main` |  | Keep entries with a function name containing `TEXT`. | All functions |
| `--exclude-function helper` |  | Drop entries with a function name containing `TEXT`. | None excluded |
| `--include-function-rx '^main$'` |  | Keep entries with a function name matching `REGEX`. | All functions |
| `--exclude-function-rx '^test_'` |  | Drop entries with a function name matching `REGEX`. | None excluded |
| `--include-function-file functions.txt` |  | Read function name substrings to keep from `FILE`. | No file |
| `--exclude-function-file functions.txt` |  | Read function name substrings to drop from `FILE`. | No file |
| `--include-stack 'main[.]cpp'` |  | Keep entries with a [stack line](#matching-entries) matching `REGEX`. | All stacks |
| `--exclude-stack 'helper[.]cpp'` |  | Drop entries with a [stack line](#matching-entries) matching `REGEX`. | None excluded |
| `--include-source main.cpp` |  | Keep entries with `TEXT` in the place of [any frame](#matching-entries): its source file and line, or its library. | All locations |
| `--exclude-source helper.cpp` |  | Drop entries with `TEXT` in the place of [any frame](#matching-entries): its source file and line, or its library. | None excluded |
| `--include-pid 1234` |  | Keep entries from process `N`. | All processes |
| `--exclude-pid 1234` |  | Drop entries from process `N`. | None excluded |
| `--include-thread 2` |  | Keep entries from thread `N`. | All threads |
| `--exclude-thread 2` |  | Drop entries from thread `N`. | None excluded |
| `--after 00:01:00` |  | Keep entries at or after `TIME`. | No lower bound |
| `--before 00:02:00` |  | Keep entries at or before `TIME`. | No upper bound |
| `--min-severity Medium` |  | Keep errors at or above `LEVEL` (`Low`, `Medium` or `High`). | No threshold |
| `--suppressions memcheck.supp` |  | Drop errors matching a Memcheck or `CoreError` rule in `FILE`. | No rules |
| `--max-errors 10` |  | Stop after writing `N` errors in total. | `0` (unlimited) |

#### Error signatures

Two errors with the same signature count as one error. A signature has two parts:

1. The kind of the error, for example `Invalid read of size 4`. For a Valgrind
   leak it is only `definitely lost` or similar, without the sizes. For a file
   descriptor it has neither the number nor the name of the file.
2. `N` frames of the first stack (`-d N`, 1 by default). They start at the first
   frame of the program itself. The frames above it are skipped: those of the
   tool, of the libraries of C, C++ and Rust (also your own copy of `strlcpy` in
   `strlcpy.c`), of any library that the log shows as `in /usr/lib/...` or
   `in /lib/...`, and of code that is no longer loaded (`???`). In a sanitizer
   report of a program built with Clang, a function without a source file is
   skipped too if a function with one called it, because Clang links its own
   functions into the program. If the stack has no other frames, the first one
   outside the tool counts.

For example, the log has this error:

```text
==1== Invalid read of size 4
==1==    at 0x4846A10: strlen (strlen.S:3)
==1==    by 0x109151: parse<int>(char*) (parse.cpp:12)
==1==    by 0x109180: main (main.cpp:5)
```

`--json` shows its signature: `Invalid read of size 4` and
`parse<T>(char*) (parse.cpp:LINE)`. With `-d 2`, `main (main.cpp:LINE)` is added.

- In Valgrind logs, addresses, array sizes and the numbers of lines and threads do
  not count, and template arguments are shortened to `<T>`. Rust writes the type in
  front of its functions, and it stays: `<app::List<T>>::new`. Two errors of one kind
  in one function are therefore one error. The name of the source file counts, without
  `-g` that of the program, and so does the number of a lambda, as in
  `{lambda(int)#2}`. Sizes that follow the data do not:
  `overlap in strncpy(0x4a, 0x4c, 5)`, `fishy ... value: -33`. A folder counts only
  when `--fullpath-after=` adds it. To compare runs of two checkouts with that option,
  start each from its top folder with `--fullpath-after="$PWD/"`.
- In sanitizer reports, the frames keep their line, column and template
  arguments. Only their numbers, addresses and build IDs do not count. A frame
  without a function name keeps its offset in the module, such as `(/app+0x20)`.
  The folder of a source file counts. To compare runs of two checkouts, start the
  program from the top folder of each with
  `ASAN_OPTIONS="strip_path_prefix='$PWD/'"`.
- Endings such as `.constprop.0` and `[clone .isra.0]` do not count. The compiler
  gives them to its copies of a function.
- Valgrind cannot always name an inlined function, above all in programs built with
  `gcc -flto`. Its `UnknownInlinedFun` does not count for the depth: the signature
  goes on to the next function with a name. All `???` of one file look alike. Build
  with `-g`, or take more frames with `-d`.
- Valgrind shows an inlined C++ function without its class, so two functions `next`
  in one file look alike. Take more frames with `-d`.
- An inlined lambda is only `operator()`, also in reports of GCC's sanitizers. The
  function that holds it therefore counts too.
- `-d 0` skips nothing. It takes all frames of all stacks. For Valgrind it also
  takes the notes between them, such as `Address 0x0 is not stack'd`. An address
  near zero counts in such a note.

Compare builds with the same compiler, optimization level and `-g` level. An inlined
C++ function can stand in the log without its namespace and parameters, which is
another name. Give both runs the same options too: with a shorter stack
(`--num-callers`) or another `fast_unwind_on_malloc` in `ASAN_OPTIONS` an error can
stand at another function.

The depth can be 0 to 1000. Changing it alone does not remove duplicates.

Duplicate removal applies across all inputs, after the filters. It keeps the
error that ends first in the log. This matters when the reports of two processes
are mixed.
`--max-errors` counts the errors written from all inputs, after filtering and
duplicate removal. Banners do not count. Once the limit is reached, the program
opens no further input.

#### Matching entries

- The error type of a Valgrind entry is its headline, such as
  `Invalid read of size 4`. In a sanitizer report it is a short name, such as
  `heap-buffer-overflow` or `Direct leak`. `--detailed-json` shows it as
  `errorType`.
- `TEXT` is a case-sensitive substring. `REGEX` is a regular expression in
  the ECMAScript syntax of `std::regex`. It can match anywhere in the text.
  Inline flags such as `(?i)` are unsupported. Use `[Ii]nvalid` to match
  `Invalid` or `invalid`.
  Type and function files contain one literal substring per line. Blank
  lines are ignored. Spaces at the start or end of a pattern count, and `#`
  does not start a comment.
- An include file needs at least one pattern. An exclude file may be empty.
- Function and source filters search all frames: library frames and later stacks
  too, not only the frames of the [signature](#error-signatures). The depth does
  not change this. Valgrind shows source directories only with
  `--fullpath-after=`, while sanitizers write full paths.
- `--include-stack` and `--exclude-stack` search the lines that `--detailed-json`
  shows as `stackTrace`. For Valgrind this includes the notes, and the blanks at
  the start of a line are gone. The error type is not searched. Addresses, except
  one near zero behind the word "address", and the words `at` and `by` are there
  only with `-v`, so a pattern such as `at 0x` needs `-v`. The filters for the
  error type also need `-v` to find an address in it.
- Repeat an include filter to accept any of its values. `--include-type`,
  `--include-type-rx` and `--include-type-file` belong to one category, so a match
  of any of them is enough. An entry must match every active category. For
  instance, a type filter and a function filter must both match. Any exclusion
  drops the entry.
- The same process or thread ID cannot be both included and excluded.
- Each Valgrind process starts on thread 1. A thread heading sets the thread
  for subsequent entries of that process. AddressSanitizer numbers threads from 0
  (`T0` is the main thread). `--include-thread` drops sanitizer reports that name
  no thread, such as LeakSanitizer leaks, and all text that is no error, such as
  the heap summary. The errors that `valgrind -s` lists again at the end keep
  their threads. A race that Helgrind or DRD reports between two threads
  belongs to the thread in its first line.
- Time filters need timestamps, for example from `valgrind --time-stamp=yes`.
  Use elapsed time such as `01:00.5` or `00:01:00.5`, or as the log shows it,
  with the days in front: `00:00:01:00.500`. Dates are not accepted. Both bounds
  are inclusive. `--after` must be earlier than or equal to `--before`.
  Entries without a timestamp are dropped.
- `Low` includes still-reachable memory. `Medium` includes lost memory and
  LeakSanitizer leaks. `High` includes invalid reads and writes,
  AddressSanitizer errors and every other error with a stack trace. Any
  threshold also drops text that is no error: the banner, the summaries and
  Helgrind's paragraphs such as `Thread #2 was created`.
- A [Valgrind suppression](ADVANCED.md#custom-filtering-rules) must match
  the error kind and the stack frames in order.

### Output

| Example arguments | Short form | Purpose | Default |
|---|---|---|---|
| `--output filtered.log` | `-o FILE` | Write the main output to `FILE`. | Standard output |
| `--verbose` | `-v` | Keep addresses, frame prefixes and register values. Colors in the log are removed all the same. | Scrub addresses |
| `--color=never` |  | Color text (`auto`, `always` or `never`). | `auto` |
| `--context 3` |  | Show up to `N` source lines on each side of the error line. | `0` (off) |
| `--json` | `-j` | Write one JSON object per error, one per line. | Text |
| `--json-array` |  | Write errors as a single JSON array. | Off |
| `--detailed-json` |  | Write JSON with error type, IDs and stack details. | Off |
| `--github-actions` |  | Add GitHub Actions error annotations to text output. | Off |
| `--rotate-size-mb 10 -o filtered.log` |  | Rotate before the next entry would exceed `N` MB (needs `-o`). | `0` (off) |
| `--rotate-backups 3` |  | Keep up to `N` rotated files. | `1` |

Automatic color applies only when standard output is a terminal and `-o`
is absent. The color option alone means `always`. Use `=` to specify a value.

Source context needs line numbers in the log, so build your program with `-g`.
It uses the first frame that the [signature](#error-signatures) takes at depth 1.
It reads only regular files inside the current directory after resolving
symbolic links, and no hidden ones such as `.env`. The log names these files. With a
log from someone else, use it only in a folder whose files may all be shown. Run it in
the top folder of your project: there, `../src/main.c` from a compiler in a build
folder is `src/main.c`.
If `--context` warns about a missing source file (only the first per run) or shows
another file of the same name, try `valgrind --fullpath-after="$PWD/"` to include its
directory.
Context appears in text, HTML and Markdown, where `>` marks the line of the
error, and without the mark in detailed JSON.
The maximum is 100 lines on either side.

Combine the two rotation examples to keep up to three backups named
`filtered.log.1` through `filtered.log.3`. Rotation keeps entries intact.
The backup count can be 0 to 1000. Zero discards the previous contents
on rotation. The count has no effect when rotation is off.
A new run begins `filtered.log` again but keeps the backups of the last run.
Delete them first if the files should hold one run only.

#### JSON fields

Save this log as `raw.log`:

```text
==1234== Invalid read of size 4
==1234==    at 0x1091A3: main (src/main.c:3)
```

`vglog-filter -j raw.log` prints one line:

```json
{"type":"record","raw":"==1234== Invalid read of size 4\n==1234==    main (src/main.c:3)\n","signature":"Invalid read of size 4\nmain (src/main.c:LINE)\n"}
```

`--json-array` writes the same objects. `--detailed-json` adds the fields
below `signature` in this table. `--json` on the command line does not switch off
`jsonArray` or `detailedJson` of a [config file](#config-file).


| Field | Content | When it is absent |
|---|---|---|
| `type` | Always `record`. | Never |
| `raw` | The text of the entry. | Never |
| `signature` | The [error signature](#error-signatures). | Never |
| `errorType` | The kind of error, such as `Invalid read of size 4`. | Never |
| `pid` | The process number. | The log does not show it. |
| `tid` | The thread number. | A sanitizer report names none, as for a LeakSanitizer leak. |
| `timestamp` | The time as text, such as `00:00:00:01.500`. | The log has no timestamps. |
| `stackTrace` | An array with the lines of the stack trace as text. For Valgrind also the `Address ...` line. | The entry has no stack trace. |
| `frames` | An array with one object per stack frame. | The entry has no stack frames. |
| `sourceContext` | An array of source lines. | `--context` is off, or the source file has no such line or cannot be read. |

Each object in `frames` has an `address`. Without `-v` it is an empty string for
Valgrind entries and `0xADDR` for sanitizer reports. The fields `function` and
`location` are absent when the log does not show them.

#### GitHub annotations

`--github-actions` writes one annotation per error above its text, with the
file, the line and the error type as title. The file and line are absent when
the log does not show them:

```text
::error file=src/main.c,line=3,title=Invalid read of size 4::==1234== Invalid read of size 4
```

GitHub marks the line only if it finds the file in your repository. Valgrind
writes just `main.c`, so run it in the top folder with `--fullpath-after="$PWD/"`.
A name from a build folder, such as `../src/main.c`, becomes `src/main.c`.
A sanitizer in a container that you start yourself writes the paths of the
container. If your repository is `/src` there, run the program with
`ASAN_OPTIONS="strip_path_prefix='/src/'"`.

GitHub also shows at most 10 errors of one step: `--unique` leaves out repeated
ones, and `--markdown-report "$GITHUB_STEP_SUMMARY"` shows all of them on the page
of the run. It replaces what the same step wrote there before. GitHub does not
show a page of more than 1 MiB.

Lines of the log that start with `::`, also behind blanks, get a `|` in front of
the colons, so GitHub does not run them as commands. JSON output has no annotations.

### Reports

| Example arguments | Purpose | Default |
|---|---|---|
| `--diff previous.log` | Compare unique errors with the baseline in `FILE`. | No comparison |
| `--diff previous.log --fail-on-new` | Exit with code `2` when the comparison finds at least one new error (needs `--diff`). | Off |
| `--html-report errors.html` | Write an HTML report to `FILE`. | No file |
| `--markdown-report errors.md` | Write a Markdown report to `FILE`. | No file |
| `--csv-output errors.csv` | Write errors to `FILE` as CSV. | No file |
| `--yaml-output errors.yaml` | Write errors to `FILE` as YAML. | No file |
| `--stats-json stats.json` | Write statistics to `FILE` as JSON. | No file |
| `--stats-format json -p` | Set the format of the final statistics that `-p` and `-M` print (`text` or `json`). | `text` |
| `--stats-json stats.json --detailed-stats` | Add counts by process and thread to JSON statistics. | Off |

HTML, Markdown, CSV and YAML files are additional outputs.
The CSV columns are `Timestamp`, `PID`, `TID`, `ErrorType`, `SourceFile`,
`Line`, `Function` and `Signature`. File, line and function are those of the
first frame of the program (see [Error signatures](#error-signatures)). For a frame
without source `SourceFile` names the module as the log does, for example
`in /usr/bin/app`, and `Line` is empty.
Cells hold the text of the log as it is. A spreadsheet can take one that begins
with `=`, `+`, `-` or `@` for a formula, so import the columns as text.
A YAML record has the fields `type`, `timestamp`, `pid`, `tid`, `stack` (with
`function` and `location` of every frame) and `signature`. A time, process
number, stack or location that the log does not give is left out, and so is the
thread when a sanitizer report names none. Without errors the file
holds an empty list, `[]`.

A comparison needs the logs themselves. It refuses a JSON report on either side.
The filtered text has lost the lines that end an entry: an error in it takes the
summary below it into its stack, and two errors of DRD can count as one.
All inputs together are the target. A comparison always uses
unique [error signatures](#error-signatures) and reads both sides completely,
even with `--max-errors`. Only one side can be standard input (`-`). The result
goes to standard output as text or, with any of the JSON options, as one JSON object. HTML and Markdown reports
show the comparison summary, the new and the fixed errors. With `--context` they show
the source lines of the new ones only, because the files can have changed since the
baseline. Comparisons skip the normal output file, CSV, YAML and statistics. They also
ignore `--github-actions`, `--color`, `-p` and `-M`, and their text and JSON have no
source lines. A comparison always writes three progress lines to standard error,
so `2>&1` mixes them into the JSON and makes it invalid.

A change above an error moves it to another line. In sanitizer reports such an
error is neither new nor fixed, because a comparison ignores their line and column
numbers. If a function gets one more error of a kind that it already had, the
result counts one new error but can name another of them.

AddressSanitizer ends the program at the first error. Once that one is fixed, the
next one can count as new. A program built with `-fsanitize-recover=address` goes
on after most errors when you run it with `ASAN_OPTIONS=halt_on_error=0`.

The text lists the errors under `NEW ERRORS LIST` and `FIXED ERRORS LIST`, if
there are any. A line such as `[Invalid read of size 4] 1234 at main (src/main.c:3)`
has the type of the error and, if the log shows them, its process ID and place.

Without `--fail-on-new`, new errors alone do not change the exit code: it is `0`.
Add `--fail-on-new` to exit with `2` when the comparison finds at least one new
error, without changing the output. Fixed errors alone still exit with `0`. If
one side cannot be read or an output cannot be written, the exit code is `1`,
and an interrupted comparison exits with `130`. Scripts that parse JSON can still
read `stats.totalNew`.

```bash
vglog-filter --diff previous.log --fail-on-new --json raw.log > diff.json
```

Save the log under [Error signatures](#error-signatures) as `previous.log` and
compare it with `raw.log` from [JSON fields](#json-fields). The command above writes
one object:

```json
{
  "stats": {
    "totalNew": 1,
    "totalFixed": 1,
    "totalCommon": 0,
    "regressionRate": 100,
    "fixRate": 100
  },
  "newErrors": [
    {
      "type": "Invalid read of size 4",
      "pid": 1234,
      "function": "main",
      "location": "src/main.c:3",
      "signature": "Invalid read of size 4\nmain (src/main.c:LINE)\n"
    }
  ],
  "fixedErrors": [
    {
      "type": "Invalid read of size 4",
      "pid": 1,
      "function": "parse<int>(char*)",
      "location": "parse.cpp:12",
      "signature": "Invalid read of size 4\nparse<T>(char*) (parse.cpp:LINE)\n"
    }
  ]
}
```

`--json-array` and `--detailed-json` write the same object, not an array.

| Field | Meaning |
|---|---|
| `stats.totalNew` | Number of errors that are only in the target. |
| `stats.totalFixed` | Number of errors that are only in the baseline. |
| `stats.totalCommon` | Number of errors that are in both. |
| `stats.regressionRate` | New errors as a percentage of the baseline errors. It can exceed 100. |
| `stats.fixRate` | Fixed errors as a percentage of the baseline errors. |
| `newErrors`, `fixedErrors` | Lists of the new and the fixed errors. A list can be empty. |
| `type`, `pid` | Error type (text) and process ID (number) of an error in a list. A process ID that the log does not show is left out. |
| `function`, `location` | Function and place of the first frame of the program (see [Error signatures](#error-signatures)). A value that the log does not show is left out. |
| `signature` | The [error signature](#error-signatures). |

If the baseline has no errors, `regressionRate` is 100 when there is a new error
and 0 otherwise. `fixRate` is then 0.

In scripts, use `--stats-json` to get the statistics. With `--stats-format json`,
the progress lines of `-p` and the memory lines of `-M` stay text and go to
standard error together with the JSON.

`blocksFound` counts every error and `filteredCount` every error that a filter has
dropped. `uniqueBlocks` and the counts by type in `errorCounts` count each
[signature](#error-signatures) of the others once, even when the output shows
duplicates. A leak counts by its kind, such as `definitely lost`. A type without
errors is absent, so a script needs a default for it:

```sh
jq -e '(.errorCounts["definitely lost"] // 0) == 0' stats.json
```

Use `--detailed-stats` together with `--stats-json`, or with
`--stats-format json` and `-p` or `-M`. It counts each signature once for every
process in `errorCountsByPid` and once for every thread that has it in
`errorCountsByTid`. Threads with the same number share one count, also when they
belong to different processes.

#### Compressed output

A `.gz` or `.zst` suffix compresses only some outputs. The others become
plain files, whatever their name is.

| Output | Compressed by the suffix |
|---|---|
| `--html-report`, `--markdown-report`, `--csv-output`, `--yaml-output`, `--dump-config` | Yes |
| `-o`, `--stats-json` | No |

To compress the main output, use a pipe: `vglog-filter raw.log | gzip > errors.log.gz`.

### Other

| Example arguments | Short form | Purpose | Default |
|---|---|---|---|
| `--config settings.json` |  | Load settings from a JSON file. | No file |
| `--dump-config current.json` |  | Write the effective settings to `FILE` as JSON and exit. | Off |
| `--progress` | `-p` | Show progress and final statistics on stderr. | Off |
| `--memory` | `-M` | Show peak memory on Linux and final statistics on stderr. | Off |
| `--version` | `-V` | Print the program version and exit. | Off |
| `--help` | `-h` | Show the command-line help and exit. | Off |

`-p` reports progress at megabyte intervals and at the end of each input.
It shows a percentage when the size is known. `-M` reports peak memory
at the start and end of processing on Linux when available. Either option
prints final statistics to standard error.

## Config File

The [config options](#other) read and write a JSON object. A dump includes
every key. You can omit any key when writing a file by hand.
A dump can be [compressed](#compressed-output), but `--config` reads only plain
files. Unpack the dump first.

Start with a short file. Save this example as `settings.json`:

```json
{
  "unique": true,
  "exclude": {"files": ["helper.cpp"]},
  "filter": {"minSeverity": "Medium"}
}
```

```bash
vglog-filter --config settings.json raw.log
```

It shows each error once and hides still-reachable memory and every error with a
frame in `helper.cpp`.

Of several `--config` files, only the last one counts, and so does the last value
of an option that takes only one, such as `--depth`. Command-line settings
override the file in any argument order. Filter lists, suppression files and markers
from both sources are combined. The default
marker applies only when neither source sets one. The program checks the
[filter rules](#matching-entries) after it joins both sources. For instance,
`--exclude-pid 1234` fails if the file includes process 1234.

An unreadable file, invalid JSON, an unknown key, a wrong type, an empty
text in a list or an out-of-range setting causes exit code 1. Use only whole
numbers without fractions or exponents. JSON may have at most 64 nested levels.
The limits are `depth` 0–1000, `context` 0–100, `jobs` 1–256 and
`rotateBackups` 0–1000.

Set `jobs` above 1 to use several threads for parsing and filtering. Results
stay in input order. Extra threads pay off only with costly regular expressions.
Ordinary logs are fastest with the default of 1. A nonzero `filter.maxErrors`
keeps processing on one thread.

Specify the main output, additional reports and comparison baseline on the
command line. A positive `rotateSizeMb` requires `-o`. You can set the
statistics file with `statsFile`.

The program can write a file with every key and its default, which you can shorten
and load again:

```bash
vglog-filter --dump-config defaults.json
```

-   Every list in `include` and `exclude` holds the values of a filter option:
    `types` those of `--include-type` and `--exclude-type`, `typesRegex` those of
    `--include-type-rx` and `--exclude-type-rx`, `functions`, `functionsRegex`,
    `pids` and `threads` in the same way, `files` those of `--include-source` and
    `--exclude-source`, `stack` those of `--include-stack` and `--exclude-stack`.
-   `statsFormat` accepts `"text"` or `"json"`.
-   `sanitizer` accepts `"auto"`, `"valgrind"` or `"asan"`.
-   `color` accepts `"auto"`, `"always"` or `"never"`. The booleans `true` and `false` mean `"always"` and `"never"`.
-   `"verbose":true` turns off `scrubRaw`, like `-v`. If both keys are `true`,
    the file is refused. Remove `scrubRaw` to keep addresses.
-   `jsonArray` and `detailedJson` also switch `json` on, like `--json-array` and `--detailed-json`.
-   `suppressions` lists files. A relative path starts at the current directory.
-   `filter.minSeverity` accepts `"Low"`, `"Medium"` or `"High"`. An empty string clears the threshold.

Sending `SIGHUP` with a config file reloads `exclude`, `include`, `suppressions`,
`filter.minSeverity`, `timeAfter` and `timeBefore`. Other settings, including
`filter.maxErrors`, stay in effect. New filters apply from the next input
line and to entries held back for trimming. If the program refuses the new
file or its filters, it prints a warning and keeps the current filters. Pattern
and suppression files named by options are not read again, only those in the file.
Without a config file, and in a comparison (`--diff`), `SIGHUP` ends the program
as usual.

## Exit Codes

-   **`0`** means the run completed successfully, even if the log holds errors (or a comparison finds new errors without `--fail-on-new`). Empty input succeeds with a warning.
-   **`1`** means an error occurred, such as an invalid option, `--fail-on-new` without `--diff`, a broken config file, unreadable input or a failed write. In a normal run, complete entries that were read before the failure are still written. A [comparison](#reports) that cannot read one side writes no result.
-   **`2`** means a [comparison](#reports) with `--diff` and `--fail-on-new` found at least one new error. An error takes precedence and gives `1`, and an interruption gives `130`.
-   **`130`** means SIGINT or SIGTERM interrupted the run. The program finishes the results and reports for the input processed so far, but a comparison that is interrupted while it reads writes no result. An error takes precedence and gives `1`. A filter that a script starts with `&` ignores SIGINT, like every command there; SIGTERM ends it.

In a pipeline, the shell normally reports only the last of these codes. If Valgrind
cannot start your program or fails itself, its message, such as `valgrind: ...` or
`==123== FATAL: ...`, goes to standard error and the code is still `0`. So does
what a sanitizer says about itself outside of a report, such as
`==123==LeakSanitizer has encountered a fatal error.` In Bash,
`set -o pipefail` makes the pipeline fail then.

Two messages of Valgrind stay in the text output: that it ran out of memory, and that
it reports no more errors, which happens after 1,000 different ones unless you use
`--error-limit=no`. With JSON, in a comparison or when a filter drops them, they go
to standard error, because the errors that follow are missing in the log.
`--exclude-pid` and `--include-pid` also drop the messages of the other processes.

Valgrind ends with the code of your program even when it finds errors. To make a
CI job fail on them, use `valgrind --error-exitcode=99` together with
`set -o pipefail`.

See the [FAQ](FAQ.md) for troubleshooting and the [Developer Guide](DEVELOPER_GUIDE.md)
and [Contributing Guide](../.github/CONTRIBUTING.md) for development.

[↑ Back to top](#usage-guide-vglog-filter)
