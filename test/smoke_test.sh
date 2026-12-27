#!/bin/bash
# Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file is part of vglog-filter and is licensed under
# the GNU General Public License v3.0 or later.
# See the LICENSE file in the project root for details.

set -euo pipefail

if [ $# -ne 1 ]; then
    echo "Usage: $0 <path_to_binary>" >&2
    exit 1
fi
BINARY_PATH=$(realpath -- "$1")

WORK_DIR=$(mktemp -d)
trap 'rm -f -- "$WORK_DIR"/*; rmdir -- "$WORK_DIR"' EXIT
cd "$WORK_DIR"

cat > sample.txt << 'EOF'
==12345== Memcheck, a memory error detector
==12345== Copyright (C) 2002-2017, and GNU GPL'd, by Julian Seward et al.
==12345== Using Valgrind-3.13.0 and LibVEX; rerun with -h for copyright info
==12345== Command: ./test_program
==12345==
==12345== Successfully downloaded debug
==12345== Invalid read of size 4
==12345==    at 0x4005A1: main (test.c:10)
==12345==  Address 0x5204040 is 0 bytes after a block of size 40 alloc'd
==12345==    at 0x4C2AB80: malloc (in /usr/lib/valgrind/vgpreload_memcheck-amd64-linux.so)
==12345==    at 0x40058E: main (test.c:8)
==12345==
==12345== HEAP SUMMARY:
==12345==     in use at exit: 40 bytes in 1 blocks
==12345==   total heap usage: 1 allocs, 0 frees, 40 bytes allocated
==12345==
==12345== LEAK SUMMARY:
==12345==    definitely lost: 40 bytes in 1 blocks
==12345==    indirectly lost: 0 bytes in 0 blocks
==12345==      possibly lost: 0 bytes in 1 blocks
==12345==    still reachable: 0 bytes in 0 blocks
==12345==         suppressed: 0 bytes in 0 blocks
==12345== Rerun with --leak-check=full to see details of leaked memory
==12345==
==12345== For counts of detected and suppressed errors, rerun with: -v
==12345== ERROR SUMMARY: 1 errors from 1 contexts (suppressed: 0 from 0)
EOF

# check TEXT [ARGUMENT...]: with these arguments and the sample as standard input the program has to succeed and print TEXT
check() {
    local text="$1" output status=0
    shift
    output=$(timeout 10 "$BINARY_PATH" "$@" < sample.txt) || status=$?
    if [ $status -ne 0 ] || [[ $output != *"$text"* ]]; then
        printf 'FAIL: arguments "%s" gave exit code %s, expected 0 and "%s" in this output:\n%s\n' "$*" $status "$text" "$output" >&2
        exit 1
    fi
}

check "Usage:" --help
check "Usage:" -h
check "vglog-filter" --version
for option in --help -h --version; do
    if "$BINARY_PATH" "$option" < sample.txt | grep -F "main (test.c:10)"; then
        echo "FAIL: $option also filters the log" >&2
        exit 1
    fi
done

for text in "Invalid read of size 4" "main (test.c:10)"; do
    check "$text"
    check "$text" sample.txt
    check "$text" -d 2 sample.txt
    check "$text" -k sample.txt
    check "$text" -v sample.txt
done

# -k keeps the text above the marker, -v keeps the addresses
check "Memcheck, a memory error detector" -k sample.txt
check "at 0x4005A1: main (test.c:10)" -v sample.txt

# The same text for a file and for standard input
"$BINARY_PATH" sample.txt > from_file.txt
"$BINARY_PATH" < sample.txt > from_input.txt
diff from_file.txt from_input.txt

echo "Smoke test passed!"
