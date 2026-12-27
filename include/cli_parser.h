// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "options.h"
#include <optional>

namespace cli {

/**
 * @brief Parses command line arguments into an Options struct.
 * @param opt Starting options. When replaying over a config file, cliFilter holds the
 * first pass's filters so pattern and suppression files are read only once.
 * @return nullopt after printing help. For --version, returns options with version
 * set so the caller can print it.
 * @throws std::runtime_error on invalid arguments.
 */
std::optional<Options> parseArgs(int argc, char* argv[], Options opt = Options{});

} // namespace cli
