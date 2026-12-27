# MemorySanitizer Limitations

MemorySanitizer finds uses of uninitialised values: the program reads memory
that nothing has written yet, and the result depends on it. It exists only in
Clang.

Valgrind's Memcheck finds the same class of errors and needs no special build.
Use it first if you only want to check the program.

## Every library must be built with it

MemorySanitizer sees only the writes of code that is compiled with
`-fsanitize=memory`. If another library fills a buffer, the buffer still counts
as uninitialised. So every library that the program uses must be built with this
flag. This includes the C++ standard library: you need a libc++ that you build
yourself with MemorySanitizer.

The libstdc++ of a Linux distribution is not built this way. A run with it
proves nothing in either direction:

- A report can be false, because the library wrote the value and
  MemorySanitizer did not see it.
- A report can also be a real error. The names in its stack do not tell you
  which of the two it is.
- A run without a report can miss an error inside the library.

Check such a report with Memcheck or with an instrumented libc++.

## MSAN Build Setup

Run these commands in the top folder of the project:

```bash
cmake -S . -B build-msan -DCMAKE_BUILD_TYPE=Debug -DDEBUG_MODE=ON -DPERFORMANCE_BUILD=OFF -DBUILD_TESTING=OFF -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_CXX_FLAGS="-fsanitize=memory -fsanitize-memory-track-origins"
cmake --build build-msan -j4
```

The program is then `build-msan/bin/Debug/vglog-filter`. This recipe uses the
standard library that Clang finds on your system. On most Linux systems that is
libstdc++, with the limits above.

## Run

```bash
build-msan/bin/Debug/vglog-filter test-workflows/test-msan-fix.txt
```

The program stops at the first report. With an uninstrumented libstdc++ this can
happen at the start, so that you see a report and no filtered log.

## The scripts hide reports

Do not use the MemorySanitizer scripts in `test-workflows/` as a proof:

- `simple_msan_test.sh` and `test_msan_fix.sh` set `exit_code=0`. The aim is
  that a report does not count as a failure. Neither script searches the output
  for reports and then fails.
- `simple_msan_test.sh` also loads `msan_suppressions.txt`, which has a rule
  that matches everything.
- `test_msan_simulation.sh` only searches the source code for some text.
