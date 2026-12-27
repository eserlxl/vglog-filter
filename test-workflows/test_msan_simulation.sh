#!/bin/bash
# Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file is part of vglog-filter and is licensed under
# the GNU General Public License v3.0 or later.
# See the LICENSE file in the project root for details.
#
# Check the built program with a sample log, --help and an empty input.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"
# shellcheck source=test-workflows/test_helper.sh
source "$SCRIPT_DIR/test_helper.sh"

if ! PROGRAM="$(find_program "${VGLOG_FILTER:-}" "$PROJECT_ROOT"/build/bin/{,Debug/,Release/}vglog-filter \
    "$PROJECT_ROOT/build-test/bin/Debug/vglog-filter")"; then
    echo "No vglog-filter in build/ or build-test/: build it first or name it in VGLOG_FILTER."
    exit 1
fi
echo "Program: $PROGRAM"
check_program "$PROGRAM"
