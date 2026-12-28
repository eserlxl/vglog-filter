#!/bin/bash
# Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file is part of vglog-filter and is licensed under
# the GNU General Public License v3.0 or later.
# See the LICENSE file in the project root for details.
#
# Functions of the workflow scripts.

# find_program GIVEN FILE...: print GIVEN when it is not empty, else the newest FILE that exists.
find_program() {
    local given="$1" file newest=""
    shift
    if [[ -n "$given" ]]; then
        realpath -m -- "$given"
        return
    fi
    for file in "$@"; do
        if [[ -x "$file" && "$file" -nt "$newest" ]]; then
            newest="$file"
        fi
    done
    [[ -n "$newest" ]] && printf '%s\n' "$newest"
}

# expect NAME WANTED UNWANTED COMMAND...: compare what COMMAND prints, and then its exit code, with two patterns.
expect() {
    local name="$1" wanted="$2" unwanted="$3" output
    shift 3
    output="$(timeout 10 "$@" 2>&1; echo "exit code $?")"
    # shellcheck disable=SC2053 # patterns
    if [[ "$output" == $wanted && "$output" != $unwanted ]]; then
        echo "PASS: $name"
    else
        printf 'FAIL: %s\nExpected: %s\nGot:\n%s\n' "$name" "$wanted" "$output"
        return 1
    fi
}

# check_program PROGRAM: what every build of vglog-filter has to do, without a report of a sanitizer.
check_program() {
    local program="$1" failed=0
    local read_error='{*"errorType":"Invalid read of size 4"*"frames":\[{"address":"","function":"main","location":"test.c:10"}*}*exit code 0'
    local second_line=$'*\n*\n*'
    cd "$(dirname "${BASH_SOURCE[0]}")" || return 1 # the program takes only relative names without ".."
    expect "log file" "$read_error" "$second_line" "$program" --detailed-json test-msan-fix.txt || failed=1
    expect "standard input" "$read_error" "$second_line" "$program" --detailed-json < test-msan-fix.txt || failed=1
    expect "--help" $'Usage: *\nexit code 0' '*MemorySanitizer*' "$program" --help || failed=1
    expect "empty input" $'Warning: Nothing to read in \'-\'\nexit code 0' "" "$program" < /dev/null || failed=1
    return $failed
}
