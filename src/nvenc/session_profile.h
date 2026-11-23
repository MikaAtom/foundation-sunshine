/**
 * @file src/nvenc/session_profile.h
 * @brief Per-session NVENC profiles: lighter settings for spectator sessions and per-mode preset overrides.
 *
 * SDK-independent (no nvEncodeAPI.h) so the rules have their own unit test.
 *
 * One NVENC engine is shared by every session of the host. A 4K60 primary stream with full P4 + two-pass
 * leaves little room for 1080p spectator streams encoded with the same settings, and the frame budget guard
 * only looks at one session at a time. The profiles let the spectators use a cheap preset while the primary
 * keeps the configured quality, and let a known mode (e.g. 4K90) run a preset the guard would otherwise lower.
 */
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "nvenc_config.h"

namespace nvenc {

  /**
   * @brief Parse `nvenc_preset_override`: comma-separated `WxH@FPS:P[:twopass[:aq]]` rules.
   *
   * `twopass` is `disabled`, `quarter_res` or `full_res`; `aq` is `on`/`off` (also true/false, 1/0,
   * enabled/disabled). An empty field (`3840x2160@90:3::off`) keeps the global setting. Invalid rules are
   * skipped and described in `errors`; the valid ones are returned in order.
   */
  std::vector<nvenc_preset_override_rule>
  parse_preset_overrides(std::string_view text, std::vector<std::string> *errors = nullptr);

  /**
   * @brief Parse a two-pass setting: `disabled` (also `off`, `none`), `quarter_res` (`quarter`) or `full_res`
   *        (`full`), any case, surrounding spaces ignored. Anything else is nullopt.
   */
  std::optional<nvenc_two_pass>
  parse_two_pass_setting(std::string_view text);

  /**
   * @brief Parse `nvenc_secondary_twopass`. An invalid value falls back to `disabled`, the lighter setting the
   *        secondary profile exists for, never to the heavier `quarter_res`.
   * @param valid Set to whether `text` was a valid setting.
   */
  nvenc_two_pass
  parse_secondary_two_pass(std::string_view text, bool *valid = nullptr);

  /**
   * @brief Resolve the session profile for an encode of `width`x`height` at `fps` and apply it to `config`.
   *
   * Order: the first matching override rule, then the secondary profile (encode pixels <= secondary_max_pixels
   * when that is non-zero), else primary. A primary session's configuration is left exactly as it was.
   * Sets `config.session_profile` and, for an override, `config.bypass_frame_budget_guard`.
   * @return The resolved profile.
   */
  nvenc_session_profile
  apply_session_profile(nvenc_config &config, int width, int height, double fps);

  /**
   * @brief The rule of `rules` matching `width`x`height` at `fps` (rounded to the nearest integer), or nullptr.
   */
  const nvenc_preset_override_rule *
  find_preset_override(const std::vector<nvenc_preset_override_rule> &rules, int width, int height, double fps);

  /// `primary`, `secondary` or `override`.
  const char *
  session_profile_name(nvenc_session_profile profile);

  /// `disabled`, `quarter_res` or `full_res` (the configuration file spelling).
  const char *
  two_pass_name(nvenc_two_pass two_pass);

  /// One line for the log: profile, preset, two-pass, spatial AQ and the frame budget guard state.
  std::string
  describe_session_profile(const nvenc_config &config);

  /// Format a rule back into the configuration spelling, e.g. `3840x2160@90:3:quarter_res:off`.
  std::string
  format_preset_override(const nvenc_preset_override_rule &rule);

}  // namespace nvenc
