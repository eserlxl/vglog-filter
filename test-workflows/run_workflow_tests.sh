#!/bin/bash
# Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file is part of vglog-filter and is licensed under
# the GNU General Public License v3.0 or later.
# See the LICENSE file in the project root for details.
#
# Run the workflow scripts and write test_results/summary.txt and test_results/detailed.log in the project folder.

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
RESULTS="$(dirname "$SCRIPT_DIR")/test_results"

mkdir -p "$RESULTS" && : > "$RESULTS/detailed.log" || exit 1
total=0 passed=0 failed=0 skipped=0
for name in test_msan_simulation.sh simple_msan_test.sh; do
    start=$SECONDS
    output="$(timeout "${TEST_TIMEOUT:-300}" bash "$SCRIPT_DIR/$name" 2>&1)"
    case $? in
        0) status=PASSED passed=$((passed + 1)) ;;
        77) status=SKIPPED skipped=$((skipped + 1)) ;;
        124) status=TIMEOUT failed=$((failed + 1)) ;;
        *) status=FAILED failed=$((failed + 1)) ;;
    esac
    total=$((total + 1))
    printf '[%(%F %T)T] %s: %s (%ds)\n%s\n' -1 "$name" "$status" $((SECONDS - start)) "$output" |
        tee -a "$RESULTS/detailed.log" || exit 1
done
printf 'Total tests: %d\nPassed: %d\nFailed: %d\nSkipped: %d\n' $total $passed $failed $skipped |
    tee "$RESULTS/summary.txt" || exit 1
[[ $failed -eq 0 && $passed -gt 0 ]]
