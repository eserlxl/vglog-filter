#pragma once

namespace signalHandler {

/**
 * @brief Installs signal handlers for SIGINT and SIGTERM.
 *
 * Sets an internal atomic flag when triggered.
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

/**
 * @brief Checks if a reload signal (SIGHUP) has been received.
 * Resets the flag atomically.
 * @return true if SIGHUP was caught.
 */
[[nodiscard]] bool isReloadRequested();

} // namespace signalHandler
