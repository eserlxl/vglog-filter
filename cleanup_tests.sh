#!/bin/bash
# Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file is part of vglog-filter and is licensed under
# the GNU General Public License v3.0 or later.
# See the LICENSE file in the project root for details.
#
# Cleanup script for vglog-filter test artifacts
# Removes temporary files and test artifacts while preserving legitimate test results

cd "$(dirname "${BASH_SOURCE[0]}")" || exit 1

echo "🧹 Cleaning up test artifacts..."

# Remove workflow test directories from /tmp
echo "  Removing workflow test directories from /tmp..."
rm -rf /tmp/vglog-filter-test-* 2>/dev/null || true

# Git knows which files belong to the project. Without a checkout of its own (a source archive, perhaps inside
# another repository) nothing is removed here.
if [ "$(git rev-parse --show-toplevel 2>/dev/null)" = "$(pwd -P)" ]; then
    echo "  Removing test files from root directory..."
    git clean -fxq -- ':(glob)test_*' ':(glob)vglog-filter' ':(glob)*.o'
fi

# Optional: Clean test_results directory (uncomment if you want to remove all test outputs)
# echo "  Removing test results directory..."
# rm -rf test_results

echo "✅ Cleanup completed!"
echo ""
echo "Note: test_results/ directory was preserved as it contains legitimate test outputs."
echo "      If you want to remove all test results, uncomment the relevant line in this script." 