#!/bin/bash
# Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file is part of vglog-filter and is licensed under
# the GNU General Public License v3.0 or later.
# See the LICENSE file in the project root for details.
#
# The checks of test_msan_simulation.sh for a program that is built with MemorySanitizer. Exit code 77: there is none.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"
# shellcheck source=test-workflows/test_helper.sh
source "$SCRIPT_DIR/test_helper.sh"

if ! PROGRAM="$(find_program "${MSAN_VGLOG_FILTER:-}" "$PROJECT_ROOT"/build-msan/bin/{,*/}vglog-filter)"; then
    echo "No MemorySanitizer build in build-msan/. Build it with clang++ and -fsanitize=memory, together with a libc++"
    echo "that is built with MemorySanitizer too, or name it in MSAN_VGLOG_FILTER."
    exit 77
fi
if ! grep -qa __msan_init "$PROGRAM"; then
    echo "$PROGRAM is not built with MemorySanitizer."
    exit 1
fi
unset MSAN_OPTIONS # none of them may hide a report
echo "Program: $PROGRAM"
check_program "$PROGRAM"
