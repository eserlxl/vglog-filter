#include "signal_handler.h"
#include <atomic>
#include <csignal>

namespace signalHandler {

namespace {
std::atomic_bool g_stop_requested{false};
std::atomic_bool g_reload_requested{false};

void handle_signal(int signal) {
  if (signal == SIGINT || signal == SIGTERM) {
    g_stop_requested.store(true, std::memory_order_relaxed);
  } else if (signal == SIGHUP) {
    g_reload_requested.store(true, std::memory_order_relaxed);
  }
}
} // namespace

void install() {
  struct sigaction sa{};
  sa.sa_handler = handle_signal;
  sigemptyset(&sa.sa_mask);
  // Do not set SA_RESTART: we want blocking IO to return EINTR
  sa.sa_flags = 0;

  sigaction(SIGTERM, &sa, nullptr);
  // A script starts "command &" with SIGINT ignored, so that Ctrl+C ends only the command in front.
  struct sigaction inherited{};
  sigaction(SIGINT, nullptr, &inherited);
  if (inherited.sa_handler != SIG_IGN) sigaction(SIGINT, &sa, nullptr);
  signal(SIGCHLD, SIG_DFL); // ignored by the program that started this one, it would hide how gzip and zstd ended
}

void installReload() {
  struct sigaction sa{};
  sa.sa_handler = handle_signal;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART; // a blocked read must survive SIGHUP
  sigaction(SIGHUP, &sa, nullptr);
}

bool isStopRequested() {
  return g_stop_requested.load(std::memory_order_relaxed);
}

bool consumeReloadRequest() {
  return g_reload_requested.exchange(false, std::memory_order_relaxed);
}

} // namespace signalHandler
