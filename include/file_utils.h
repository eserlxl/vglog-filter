// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#pragma once

#include <cstddef>
#include <cstdio>
#include <iosfwd>
#include <memory> 
#include <string>
#include <string_view>
#include <vector>

struct FileCloser {
    void operator()(std::FILE* fp) const noexcept { std::fclose(fp); }
};
using FileHandle = std::unique_ptr<std::FILE, FileCloser>;

// Progress helpers
void reportProgress(std::size_t bytesProcessed, std::size_t totalBytes, std::string_view filename,
                    bool isLast = false);
[[nodiscard]] std::size_t getMemoryUsageMb() noexcept;
void reportMemoryUsage(std::string_view operation, std::string_view filename = {});

// File helpers
// Reads a pattern file, one pattern per line. Strips a trailing carriage return and skips blank
// lines, because an empty pattern would match every entry.
[[nodiscard]] std::vector<std::string> readFileLines(std::string_view fname);

// Opens a file for reading. Handles .gz files transparently.
[[nodiscard]] std::unique_ptr<std::istream> openInputFile(const std::string& path);

struct OutputCloser {
    void operator()(std::ostream* out) const noexcept;
};
using OutputFile = std::unique_ptr<std::ostream, OutputCloser>;

// Opens a file for writing. Handles .gz files transparently via pipe.
[[nodiscard]] OutputFile openOutputFile(const std::string& path);

/// True if an output could not be completed. Check after the writers are destroyed.
[[nodiscard]] bool outputFailed();
void recordOutputFailure() noexcept;
void flushOutput(std::ostream& out) noexcept;
