# VGLOG-FILTER Test Workflows

- `run_workflow_tests.sh` runs the workflow scripts.
- `test_msan_simulation.sh` checks the built program with the sample log `test-msan-fix.txt`, with `--help` and with
  an empty input. It takes the newest program in `build/` and `build-test/`, or the one named in `VGLOG_FILTER`.
- `simple_msan_test.sh` runs the same checks with a MemorySanitizer build in `build-msan/` or named in
  `MSAN_VGLOG_FILTER`; every report of the sanitizer is a failure. Without such a build it ends with 77, which means
  skipped. The C++ library has to be built with MemorySanitizer too, otherwise its reports say nothing about the program.
- `test_msan_fix.sh` only starts `simple_msan_test.sh`.
- `test_helper.sh` holds the functions that the scripts share.
