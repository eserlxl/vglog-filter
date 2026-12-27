# VGLOG-FILTER Test Workflows

`run_workflow_tests.sh` runs the two test scripts and writes `test_results/summary.txt` and
`test_results/detailed.log` in the project folder. It ends with 1 when a script fails, when none passes or when
one of the two files cannot be written. A script may take 300 seconds; `TEST_TIMEOUT` sets another limit.

- `test_msan_simulation.sh` checks the built program with the sample log `test-msan-fix.txt`, with `--help` and with
  an empty input. It takes the newest program in `build/` and `build-test/`, or the one named in `VGLOG_FILTER`, and
  fails when there is none.
- `simple_msan_test.sh` runs the same checks with a MemorySanitizer build in `build-msan/` or named in
  `MSAN_VGLOG_FILTER`. Every report of the sanitizer and a program without MemorySanitizer is a failure; without any
  program the script ends with 77, which means skipped. The C++ library has to be built with MemorySanitizer too,
  otherwise the reports say nothing about the program.
- `test_msan_fix.sh` only starts `simple_msan_test.sh`.
- `test_helper.sh` holds the functions that the scripts share.
