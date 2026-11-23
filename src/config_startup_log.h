/**
 * @file src/config_startup_log.h
 * @brief Configuration summaries logged once the log file is open.
 *
 * config::parse runs before logging::init, so anything it logs only reaches
 * stdout. These functions write the relevant parse results to sunshine.log;
 * main calls them right after logging::init. Kept out of config.h so adding
 * one does not rebuild everything that includes the configuration.
 */
#pragma once

namespace config {
  /**
   * @brief Log the active video_pacing_lan_exempt rule and every rejected video_pacing_lan_cidrs entry.
   */
  void
  log_video_pacing_lan_rules();
}  // namespace config
