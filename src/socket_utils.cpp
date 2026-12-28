// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "socket_utils.h"
#include "signal_handler.h"

#include <cerrno>
#include <charconv>
#include <cstring>
#include <memory>
#include <netdb.h>
#include <stdexcept>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>

namespace socket_utils {

std::FILE* openTcp(const std::string& uri) {
  constexpr std::string_view kScheme = "tcp://";
  const std::size_t colon = uri.rfind(':');
  std::string host;
  if (uri.starts_with(kScheme) && colon > kScheme.size()) {
    host = uri.substr(kScheme.size(), colon - kScheme.size());
  }
  if (host.size() > 2 && host.front() == '[' && host.back() == ']') {
    host = host.substr(1, host.size() - 2);
  }
  const std::string port = uri.substr(colon + 1);
  unsigned portNumber = 0;
  const auto [end, err] = std::from_chars(port.data(), port.data() + port.size(), portNumber);
  if (host.empty() || err != std::errc{} || end != port.data() + port.size() || portNumber < 1 ||
      portNumber > 65535) {
    throw std::runtime_error("Invalid address (expected tcp://host:port): " + uri);
  }

  addrinfo hints{};
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* found = nullptr;
  if (const int rc = getaddrinfo(host.c_str(), port.c_str(), &hints, &found); rc != 0) {
    throw std::runtime_error("Cannot resolve " + uri + ": " + gai_strerror(rc));
  }
  const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> addresses(found, freeaddrinfo);

  int lastError = 0;
  // Ctrl+C during the search for the name or the wait for one address counts for all addresses of the host.
  for (const addrinfo* a = found; a != nullptr && !signalHandler::isStopRequested(); a = a->ai_next) {
    const int fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
    if (fd >= 0 && connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
      if (std::FILE* fp = fdopen(fd, "r")) {
        return fp;
      }
    }
    lastError = errno;
    if (fd >= 0) {
      close(fd);
    }
  }
  throw std::runtime_error("Cannot connect to " + uri + ": " + std::strerror(lastError));
}

} // namespace socket_utils
