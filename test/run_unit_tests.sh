#!/bin/bash
# Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file is part of vglog-filter and is licensed under
# the GNU General Public License v3.0 or later.
# See the LICENSE file in the project root for details.
#
# Builds the C++ unit tests with sanitizers and runs them. The logs go to test_results/.

set -uo pipefail
trap 'trap - INT; kill -INT $$' INT

CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." || exit 1
mkdir -p test_results && rm -f -- test_results/{cmake_config,build,ctest_detailed}.log || exit 1

step() {
    local name="$1" log="test_results/$2"
    shift 2
    echo "[INFO] $name..."
    "$@" > "$log" 2>&1 && return
    echo "[ERROR] $name failed. Check $log"
    exit 1
}

step "Configuring CMake" cmake_config.log cmake -S . -B build-test -DCMAKE_BUILD_TYPE=Debug \
    -DDEBUG_MODE=ON -DPERFORMANCE_BUILD=OFF -DBUILD_TESTING=ON -DENABLE_SANITIZERS=ON -DWARNING_MODE=ON
step "Building tests" build.log cmake --build build-test --config Debug --parallel "${JOBS:-$(nproc)}"
ctest --test-dir build-test --output-on-failure --no-tests=error 2>&1 | tee test_results/ctest_detailed.log
