/**
 * @file src/nvenc/session_profile.cpp
 * @brief Definitions for the per-session NVENC profiles.
 */
#include "session_profile.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>

namespace nvenc {

  namespace {
    std::string_view
    trim(std::string_view text) {
      while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
      while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
      return text;
    }

    std::string
    lower(std::string_view text) {
      std::string out { text };
      std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
      return out;
    }

    std::optional<int>
    parse_int(std::string_view text) {
      text = trim(text);
      if (text.empty()) return std::nullopt;
      int value = 0;
      const auto *begin = text.data();
      const auto *end = text.data() + text.size();
      const auto [ptr, ec] = std::from_chars(begin, end, value);
      if (ec != std::errc {} || ptr != end) return std::nullopt;
      return value;
    }

    std::optional<nvenc_two_pass>
    parse_two_pass(std::string_view text) {
      const auto value = lower(trim(text));
      if (value == "disabled" || value == "off" || value == "none") return nvenc_two_pass::disabled;
      if (value == "quarter_res" || value == "quarter") return nvenc_two_pass::quarter_resolution;
      if (value == "full_res" || value == "full") return nvenc_two_pass::full_resolution;
      return std::nullopt;
    }

    std::optional<bool>
    parse_bool(std::string_view text) {
      const auto value = lower(trim(text));
      if (value == "on" || value == "true" || value == "1" || value == "enabled" || value == "enable" || value == "yes") return true;
      if (value == "off" || value == "false" || value == "0" || value == "disabled" || value == "disable" || value == "no") return false;
      return std::nullopt;
    }

    /// Split on `separator`, keeping empty fields.
    std::vector<std::string_view>
    split(std::string_view text, char separator) {
      std::vector<std::string_view> fields;
      std::size_t start = 0;
      while (true) {
        const auto pos = text.find(separator, start);
        if (pos == std::string_view::npos) {
          fields.push_back(text.substr(start));
          break;
        }
        fields.push_back(text.substr(start, pos - start));
        start = pos + 1;
      }
      return fields;
    }

    std::optional<nvenc_preset_override_rule>
    parse_rule(std::string_view text, std::string &error) {
      const auto fields = split(text, ':');
      if (fields.size() < 2 || fields.size() > 4) {
        error = "expected WxH@FPS:P[:twopass[:aq]]";
        return std::nullopt;
      }

      nvenc_preset_override_rule rule;
      const auto mode = lower(trim(fields[0]));
      const auto x = mode.find('x');
      const auto at = mode.find('@');
      if (x == std::string::npos || at == std::string::npos || at < x) {
        error = "mode must be WxH@FPS";
        return std::nullopt;
      }
      const auto width = parse_int(std::string_view { mode }.substr(0, x));
      const auto height = parse_int(std::string_view { mode }.substr(x + 1, at - x - 1));
      const auto fps = parse_int(std::string_view { mode }.substr(at + 1));
      if (!width || !height || !fps || *width <= 0 || *height <= 0 || *fps <= 0) {
        error = "mode must be WxH@FPS with positive integers";
        return std::nullopt;
      }
      rule.width = *width;
      rule.height = *height;
      rule.fps = *fps;

      auto preset_text = lower(trim(fields[1]));
      if (!preset_text.empty() && preset_text.front() == 'p') preset_text.erase(0, 1);
      const auto preset = parse_int(preset_text);
      if (!preset || *preset < 1 || *preset > 7) {
        error = "preset must be 1-7";
        return std::nullopt;
      }
      rule.preset = *preset;

      if (fields.size() >= 3 && !trim(fields[2]).empty()) {
        rule.two_pass = parse_two_pass(fields[2]);
        if (!rule.two_pass) {
          error = "two-pass must be disabled, quarter_res or full_res";
          return std::nullopt;
        }
      }
      if (fields.size() >= 4 && !trim(fields[3]).empty()) {
        rule.spatial_aq = parse_bool(fields[3]);
        if (!rule.spatial_aq) {
          error = "spatial AQ must be on or off";
          return std::nullopt;
        }
      }
      return rule;
    }
  }  // namespace

  std::vector<nvenc_preset_override_rule>
  parse_preset_overrides(std::string_view text, std::vector<std::string> *errors) {
    std::vector<nvenc_preset_override_rule> rules;
    for (auto entry : split(text, ',')) {
      entry = trim(entry);
      if (entry.empty()) continue;
      std::string error;
      if (auto rule = parse_rule(entry, error)) {
        rules.push_back(*rule);
      }
      else if (errors) {
        errors->push_back(std::string { entry } + ": " + error);
      }
    }
    return rules;
  }

  const nvenc_preset_override_rule *
  find_preset_override(const std::vector<nvenc_preset_override_rule> &rules, int width, int height, double fps) {
    if (!(fps > 0.0) || !std::isfinite(fps)) return nullptr;
    const auto rounded_fps = static_cast<long>(std::lround(fps));
    for (const auto &rule : rules) {
      if (rule.width == width && rule.height == height && rule.fps == rounded_fps) {
        return &rule;
      }
    }
    return nullptr;
  }

  std::optional<nvenc_two_pass>
  parse_two_pass_setting(std::string_view text) {
    return parse_two_pass(text);
  }

  nvenc_two_pass
  parse_secondary_two_pass(std::string_view text, bool *valid) {
    const auto parsed = parse_two_pass(text);
    if (valid) *valid = parsed.has_value();
    return parsed.value_or(nvenc_two_pass::disabled);
  }

  nvenc_session_profile
  apply_session_profile(nvenc_config &config, int width, int height, double fps) {
    config.session_profile = nvenc_session_profile::primary;
    config.bypass_frame_budget_guard = false;

    if (const auto *rule = find_preset_override(config.preset_overrides, width, height, fps)) {
      config.quality_preset = std::clamp(rule->preset, 1, 7);
      if (rule->two_pass) config.two_pass = *rule->two_pass;
      if (rule->spatial_aq) config.adaptive_quantization = *rule->spatial_aq;
      config.session_profile = nvenc_session_profile::override_rule;
      config.bypass_frame_budget_guard = true;
      return config.session_profile;
    }

    if (config.secondary_max_pixels > 0 && width > 0 && height > 0 &&
        static_cast<std::int64_t>(width) * height <= static_cast<std::int64_t>(config.secondary_max_pixels)) {
      config.quality_preset = std::clamp(config.secondary_preset, 1, 7);
      config.two_pass = config.secondary_two_pass;
      config.adaptive_quantization = config.secondary_spatial_aq;
      config.session_profile = nvenc_session_profile::secondary;
      return config.session_profile;
    }

    return config.session_profile;
  }

  const char *
  session_profile_name(nvenc_session_profile profile) {
    switch (profile) {
      case nvenc_session_profile::primary:
        return "primary";
      case nvenc_session_profile::secondary:
        return "secondary";
      case nvenc_session_profile::override_rule:
        return "override";
    }
    return "primary";
  }

  const char *
  two_pass_name(nvenc_two_pass two_pass) {
    switch (two_pass) {
      case nvenc_two_pass::disabled:
        return "disabled";
      case nvenc_two_pass::quarter_resolution:
        return "quarter_res";
      case nvenc_two_pass::full_resolution:
        return "full_res";
    }
    return "disabled";
  }

  std::string
  describe_session_profile(const nvenc_config &config) {
    std::string out = session_profile_name(config.session_profile);
    out += ": P" + std::to_string(config.quality_preset);
    out += ", two-pass ";
    out += two_pass_name(config.two_pass);
    out += ", spatial-aq ";
    out += config.adaptive_quantization ? "on" : "off";
    out += ", frame budget guard ";
    out += config.bypass_frame_budget_guard ? "bypassed" : (config.frame_budget_guard ? "on" : "off");
    return out;
  }

  std::string
  format_preset_override(const nvenc_preset_override_rule &rule) {
    std::string out = std::to_string(rule.width) + "x" + std::to_string(rule.height) + "@" + std::to_string(rule.fps) +
                      ":" + std::to_string(rule.preset);
    if (rule.two_pass || rule.spatial_aq) {
      out += ":";
      if (rule.two_pass) out += two_pass_name(*rule.two_pass);
    }
    if (rule.spatial_aq) {
      out += ":";
      out += *rule.spatial_aq ? "on" : "off";
    }
    return out;
  }

}  // namespace nvenc
