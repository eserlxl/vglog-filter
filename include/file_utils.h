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
#include <set>
#include <string>
#include <string_view>
#include <vector>

/// For an output. On a network file system only closing it can show that the disk is full.
struct FileCloser {
    std::string path{};
    void operator()(std::FILE* fp) const noexcept;
};
using FileHandle = std::unique_ptr<std::FILE, FileCloser>;

// Progress helpers
// On a terminal a report takes the place of the one before, and only the last one ends its line.
void reportProgress(std::size_t bytesProcessed, std::size_t totalBytes, std::string_view filename,
                    bool isLast = false);
// Call it before any other text. Ends the line of a report that is still open, unless the text goes elsewhere.
void endProgressLine(std::FILE* next = stderr);
void reportMemoryUsage(std::string_view operation, std::string_view input);

// File helpers
// Reads a pattern file, one pattern per line. Strips a trailing carriage return and skips blank
// lines, because an empty pattern would match every entry.
[[nodiscard]] std::vector<std::string> readFileLines(std::string_view fname);

// Opens an input that can be read only once: a connection, a named pipe or a .gz or .zst file, which it unpacks.
// Null for any other name. A program that unpacks tells only when it is closed whether the file was complete.
using InputPipe = std::unique_ptr<std::FILE, int (*)(std::FILE*)>;
[[nodiscard]] InputPipe openInputPipe(const std::string& path);

struct OutputCloser {
    std::string path{};
    void operator()(std::ostream* out) const noexcept;
};
using OutputFile = std::unique_ptr<std::ostream, OutputCloser>;

// Opens a file for writing. Handles .gz and .zst files transparently via pipe.
[[nodiscard]] OutputFile openOutputFile(const std::string& path);

/// The outputs that could not be completed. Ask after the writers are destroyed.
[[nodiscard]] const std::set<std::string>& failedOutputs();
void recordOutputFailure(const std::string& name) noexcept;
void flushOutput(std::ostream& out, const std::string& name) noexcept;
