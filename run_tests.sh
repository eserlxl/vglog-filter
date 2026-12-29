#!/bin/bash
# Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file is part of vglog-filter and is licensed under
# the GNU General Public License v3.0 or later.
# See the LICENSE file in the project root for details.
#
# Runs the C++ unit tests and the workflow scripts, both of them even if the first suite fails.
# Usage: ./run_tests.sh, or with TEST_SUITE=0, 1 or 2 to skip the menu.

set -uo pipefail
trap 'trap - INT; kill -INT $$' INT

CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" || exit 1

choice="${TEST_SUITE:-}"
if [[ -z "$choice" ]]; then
    echo "Select a test suite to run:"
    echo "  0) ALL - Run all test suites (C++ Unit + Workflow)"
    echo "  1) Workflow - Run only shell-based workflow tests"
    echo "  2) C++ Unit - Run only C++ unit tests"
    echo "Press [Enter] or wait 5 seconds to select ALL (default)"
    if [[ -t 0 ]]; then
        read -r -t 5 -p "Enter your choice [0-2]: " choice
    else
        read -r -t 5 choice 2>/dev/null
    fi
fi
if [[ "${choice:=0}" != [012] ]]; then
    echo "Invalid selection. Defaulting to ALL."
    choice=0
fi

failed=()
if [[ "$choice" != 1 ]]; then
    printf '\n=== C++ Unit Tests ===\n'
    ./test/run_unit_tests.sh || failed+=("C++ Unit")
fi
if [[ "$choice" != 2 ]]; then
    printf '\n=== Shell-based Workflow Tests ===\n'
    ./test-workflows/run_workflow_tests.sh || failed+=("Workflow")
fi

printf '\nFailed test suites: %s\n' "$(IFS=,; echo "${failed[*]:-none}")"
[[ ${#failed[@]} -eq 0 ]]
