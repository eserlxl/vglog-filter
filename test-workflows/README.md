# VGLOG-FILTER Test Workflows

- `run_workflow_tests.sh` runs the workflow scripts.
- `test_msan_simulation.sh` checks the built program with the sample log `test-msan-fix.txt`, with `--help` and with
  an empty input. It takes the newest program in `build/` and `build-test/`, or the one named in `VGLOG_FILTER`.
- `test_helper.sh` holds the functions that the scripts share.
- `simple_msan_test.sh` checks basic behavior of the MemorySanitizer build.
- `test_msan_fix.sh` checks the MemorySanitizer build with a sample log.
