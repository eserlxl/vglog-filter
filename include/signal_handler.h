#pragma once

namespace signalHandler {

/**
 * @brief Installs signal handlers for SIGINT and SIGTERM.
 *
 * Sets an internal atomic flag when triggered.
 * SIGINT stays ignored when it was so at the start, as in a script's "command &".
 */
void install();

/**
 * @brief Checks if a stop signal has been received.
 * @return true if SIGINT/SIGTERM was caught.
 */
[[nodiscard]] bool isStopRequested();

/**
 * @brief Makes SIGHUP request a config reload instead of ending the process.
 * Call it only when there is a config file to reload.
 */
void installReload();

/// Atomically returns and clears the SIGHUP flag.
[[nodiscard]] bool consumeReloadRequest();

} // namespace signalHandler
