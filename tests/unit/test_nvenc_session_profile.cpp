/**
 * @file tests/unit/test_nvenc_session_profile.cpp
 * @brief Tests for the per-session NVENC profiles and the frame budget guard they interact with.
 */
#include "src/nvenc/frame_budget.h"
#include "src/nvenc/session_profile.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using nvenc::nvenc_config;
using nvenc::nvenc_session_profile;
using nvenc::nvenc_two_pass;

namespace {
  /// The user's global settings in the scenarios below: P4, full two-pass, spatial AQ, guard on.
  nvenc_config
  primary_config() {
    nvenc_config config;
    config.quality_preset = 4;
    config.two_pass = nvenc_two_pass::full_resolution;
    config.adaptive_quantization = true;
    config.frame_budget_guard = true;
    return config;
  }

  nvenc_config
  with_secondary(nvenc_config config) {
    config.secondary_max_pixels = 1920 * 1080;
    config.secondary_preset = 1;
    config.secondary_two_pass = nvenc_two_pass::disabled;
    config.secondary_spatial_aq = false;
    return config;
  }
}  // namespace

TEST(NvencPresetOverrideParse, FullAndShortRules) {
  std::vector<std::string> errors;
  const auto rules = nvenc::parse_preset_overrides(" 3840x2160@90:3:quarter_res:off , 2560x1440@120:P5 ,3840x2160@60:4::on", &errors);
  EXPECT_TRUE(errors.empty());
  ASSERT_EQ(rules.size(), 3u);

  EXPECT_EQ(rules[0].width, 3840);
  EXPECT_EQ(rules[0].height, 2160);
  EXPECT_EQ(rules[0].fps, 90);
  EXPECT_EQ(rules[0].preset, 3);
  ASSERT_TRUE(rules[0].two_pass.has_value());
  EXPECT_EQ(*rules[0].two_pass, nvenc_two_pass::quarter_resolution);
  ASSERT_TRUE(rules[0].spatial_aq.has_value());
  EXPECT_FALSE(*rules[0].spatial_aq);

  EXPECT_EQ(rules[1].preset, 5);
  EXPECT_FALSE(rules[1].two_pass.has_value());
  EXPECT_FALSE(rules[1].spatial_aq.has_value());

  EXPECT_FALSE(rules[2].two_pass.has_value());
  ASSERT_TRUE(rules[2].spatial_aq.has_value());
  EXPECT_TRUE(*rules[2].spatial_aq);
}

TEST(NvencPresetOverrideParse, InvalidRulesAreSkipped) {
  std::vector<std::string> errors;
  const auto rules = nvenc::parse_preset_overrides(
    "3840x2160@90:8,foo,3840x2160:3,3840x2160@90:3:half,3840x2160@90:3:disabled:maybe,1920x1080@60:1:disabled:off,,", &errors);
  ASSERT_EQ(rules.size(), 1u);
  EXPECT_EQ(rules[0].width, 1920);
  EXPECT_EQ(errors.size(), 5u);
}

TEST(NvencPresetOverrideParse, EmptyIsNoRules) {
  std::vector<std::string> errors;
  EXPECT_TRUE(nvenc::parse_preset_overrides("", &errors).empty());
  EXPECT_TRUE(nvenc::parse_preset_overrides("  ", &errors).empty());
  EXPECT_TRUE(errors.empty());
}

TEST(NvencPresetOverrideParse, FormatRoundTrips) {
  const auto rules = nvenc::parse_preset_overrides("3840x2160@90:3:quarter_res:off,3840x2160@90:3,3840x2160@90:4::on");
  ASSERT_EQ(rules.size(), 3u);
  EXPECT_EQ(nvenc::format_preset_override(rules[0]), "3840x2160@90:3:quarter_res:off");
  EXPECT_EQ(nvenc::format_preset_override(rules[1]), "3840x2160@90:3");
  EXPECT_EQ(nvenc::format_preset_override(rules[2]), "3840x2160@90:4::on");
}

TEST(NvencSessionProfile, PrimaryIsUntouchedWithoutRules) {
  auto config = primary_config();
  EXPECT_EQ(nvenc::apply_session_profile(config, 3840, 2160, 60.0), nvenc_session_profile::primary);
  EXPECT_EQ(config.quality_preset, 4);
  EXPECT_EQ(config.two_pass, nvenc_two_pass::full_resolution);
  EXPECT_TRUE(config.adaptive_quantization);
  EXPECT_FALSE(config.bypass_frame_budget_guard);
}

TEST(NvencSessionProfile, MultiStreamPrimaryKeepsFullQuality) {
  // 4K60 primary next to two 1080p60 spectators.
  auto primary = with_secondary(primary_config());
  EXPECT_EQ(nvenc::apply_session_profile(primary, 3840, 2160, 60.0), nvenc_session_profile::primary);
  EXPECT_EQ(primary.quality_preset, 4);
  EXPECT_EQ(primary.two_pass, nvenc_two_pass::full_resolution);
  EXPECT_TRUE(primary.adaptive_quantization);

  auto spectator = with_secondary(primary_config());
  EXPECT_EQ(nvenc::apply_session_profile(spectator, 1920, 1080, 60.0), nvenc_session_profile::secondary);
  EXPECT_EQ(spectator.quality_preset, 1);
  EXPECT_EQ(spectator.two_pass, nvenc_two_pass::disabled);
  EXPECT_FALSE(spectator.adaptive_quantization);
  EXPECT_FALSE(spectator.bypass_frame_budget_guard);
}

TEST(NvencSessionProfile, Solo2K120StaysPrimary) {
  auto config = with_secondary(primary_config());
  EXPECT_EQ(nvenc::apply_session_profile(config, 2560, 1440, 120.0), nvenc_session_profile::primary);
  EXPECT_EQ(config.quality_preset, 4);
  EXPECT_EQ(config.two_pass, nvenc_two_pass::full_resolution);
}

TEST(NvencSessionProfile, SecondaryDisabledByDefault) {
  auto config = primary_config();
  EXPECT_EQ(nvenc::apply_session_profile(config, 1280, 720, 60.0), nvenc_session_profile::primary);
  EXPECT_EQ(config.quality_preset, 4);
}

TEST(NvencSessionProfile, OverrideMatchesModeAndBypassesGuard) {
  auto config = with_secondary(primary_config());
  config.preset_overrides = nvenc::parse_preset_overrides("3840x2160@90:3:quarter_res");
  EXPECT_EQ(nvenc::apply_session_profile(config, 3840, 2160, 90.0), nvenc_session_profile::override_rule);
  EXPECT_EQ(config.quality_preset, 3);
  EXPECT_EQ(config.two_pass, nvenc_two_pass::quarter_resolution);
  EXPECT_TRUE(config.adaptive_quantization);  // not named by the rule: the global setting stays
  EXPECT_TRUE(config.bypass_frame_budget_guard);

  // Other modes are not touched by the rule.
  auto other = with_secondary(primary_config());
  other.preset_overrides = config.preset_overrides;
  EXPECT_EQ(nvenc::apply_session_profile(other, 3840, 2160, 60.0), nvenc_session_profile::primary);
  EXPECT_EQ(other.quality_preset, 4);
}

TEST(NvencSessionProfile, OverrideMatchesRoundedFractionalRate) {
  auto config = primary_config();
  config.preset_overrides = nvenc::parse_preset_overrides("3840x2160@60:2");
  EXPECT_EQ(nvenc::apply_session_profile(config, 3840, 2160, 60000.0 / 1001.0), nvenc_session_profile::override_rule);
  EXPECT_EQ(config.quality_preset, 2);
}

TEST(NvencSessionProfile, OverrideWinsOverSecondary) {
  auto config = with_secondary(primary_config());
  config.preset_overrides = nvenc::parse_preset_overrides("1920x1080@60:4:disabled:on");
  EXPECT_EQ(nvenc::apply_session_profile(config, 1920, 1080, 60.0), nvenc_session_profile::override_rule);
  EXPECT_EQ(config.quality_preset, 4);
  EXPECT_EQ(config.two_pass, nvenc_two_pass::disabled);
  EXPECT_TRUE(config.adaptive_quantization);
}

TEST(NvencSessionProfile, DescribeNamesTheProfile) {
  auto config = with_secondary(primary_config());
  nvenc::apply_session_profile(config, 1920, 1080, 60.0);
  EXPECT_EQ(nvenc::describe_session_profile(config), "secondary: P1, two-pass disabled, spatial-aq off, frame budget guard on");
  config = primary_config();
  config.preset_overrides = nvenc::parse_preset_overrides("3840x2160@90:3:quarter_res:off");
  nvenc::apply_session_profile(config, 3840, 2160, 90.0);
  EXPECT_EQ(nvenc::describe_session_profile(config), "override: P3, two-pass quarter_res, spatial-aq off, frame budget guard bypassed");
}

// The frame budget guard on a single-engine RTX 3080 for the target workloads.
TEST(NvencFrameBudget, Solo2K120KeepsP4) {
  const auto verdict = nvenc::evaluate_frame_budget(4, 2560, 1440, 120.0, 1, true);
  EXPECT_FALSE(verdict.clamped);
  EXPECT_EQ(verdict.effective_preset, 4);
}

TEST(NvencFrameBudget, Solo4K90ClampsP4WhenGuarded) {
  const auto verdict = nvenc::evaluate_frame_budget(4, 3840, 2160, 90.0, 1, true);
  EXPECT_TRUE(verdict.clamped);
  EXPECT_LT(verdict.effective_preset, 4);
}

TEST(NvencFrameBudget, BypassedGuardKeepsConfiguredPreset) {
  // What nvenc_base does for an override session: guard_enabled = frame_budget_guard && !bypass.
  auto config = primary_config();
  config.preset_overrides = nvenc::parse_preset_overrides("3840x2160@90:3:quarter_res");
  nvenc::apply_session_profile(config, 3840, 2160, 90.0);
  const auto verdict = nvenc::evaluate_frame_budget(config.quality_preset, 3840, 2160, 90.0, 1,
    config.frame_budget_guard && !config.bypass_frame_budget_guard);
  EXPECT_FALSE(verdict.clamped);
  EXPECT_EQ(verdict.effective_preset, 3);
}

TEST(NvencFrameBudget, Primary4K60KeepsP4) {
  const auto verdict = nvenc::evaluate_frame_budget(4, 3840, 2160, 60.0, 1, true);
  EXPECT_FALSE(verdict.clamped);
  EXPECT_EQ(verdict.effective_preset, 4);
}

// L2: nvenc_secondary_twopass accepts the usual spellings and never falls back to the heavier quarter_res.
TEST(NvencSecondaryTwoPass, AcceptsOffAsDisabled) {
  bool valid = false;
  EXPECT_EQ(nvenc::parse_secondary_two_pass("off", &valid), nvenc::nvenc_two_pass::disabled);
  EXPECT_TRUE(valid);
  EXPECT_EQ(nvenc::parse_secondary_two_pass("disabled", &valid), nvenc::nvenc_two_pass::disabled);
  EXPECT_TRUE(valid);
  EXPECT_EQ(nvenc::parse_secondary_two_pass(" Quarter_Res ", &valid), nvenc::nvenc_two_pass::quarter_resolution);
  EXPECT_TRUE(valid);
  EXPECT_EQ(nvenc::parse_secondary_two_pass("full_res", &valid), nvenc::nvenc_two_pass::full_resolution);
  EXPECT_TRUE(valid);
}

TEST(NvencSecondaryTwoPass, InvalidFallsBackToDisabled) {
  bool valid = true;
  EXPECT_EQ(nvenc::parse_secondary_two_pass("quater_res", &valid), nvenc::nvenc_two_pass::disabled);
  EXPECT_FALSE(valid);
  valid = true;
  EXPECT_EQ(nvenc::parse_secondary_two_pass("", &valid), nvenc::nvenc_two_pass::disabled);
  EXPECT_FALSE(valid);
  EXPECT_EQ(nvenc::parse_secondary_two_pass("2"), nvenc::nvenc_two_pass::disabled);
  EXPECT_FALSE(nvenc::parse_two_pass_setting("bogus"));
  EXPECT_EQ(nvenc::parse_two_pass_setting("none"), nvenc::nvenc_two_pass::disabled);
}
