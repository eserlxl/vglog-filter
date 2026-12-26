// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdio>
#include <string>

namespace socket_utils {

/**
 * @brief Connects to a "tcp://host:port" (or "tcp://[ipv6]:port") address.
 * @return Readable stream over the connection; release it with fclose().
 * @throws std::runtime_error on a malformed address or a failed connection.
 */
std::FILE* openTcp(const std::string& uri);

} // namespace socket_utils
