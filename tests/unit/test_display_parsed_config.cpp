/**
 * @file test_display_parsed_config.cpp
 * @brief make_parsed_config: no_operation resolution/refresh-rate options.
 *
 * `resolution_change = no_operation` and `refresh_rate_change = no_operation`
 * keep a physical display's mode untouched, while a virtual display (VDD) still
 * adopts the mode the client asked for.
 */
#include <tuple>

#include <gtest/gtest.h>

#include "src/config.h"
#include "src/display_device/parsed_config.h"
#include "src/rtsp.h"

namespace {
  using display_device::parsed_config_t;

  config::video_t
  no_operation_config() {
    config::video_t video {};
    video.output_name.clear();
    video.display_device_prep = static_cast<int>(parsed_config_t::device_prep_e::no_operation);
    video.resolution_change = static_cast<int>(parsed_config_t::resolution_change_e::no_operation);
    video.refresh_rate_change = static_cast<int>(parsed_config_t::refresh_rate_change_e::no_operation);
    video.hdr_prep = static_cast<int>(parsed_config_t::hdr_prep_e::no_operation);
    return video;
  }

  rtsp_stream::launch_session_t
  client_session(int width, int height, int fps, bool use_vdd) {
    rtsp_stream::launch_session_t session {};
    session.width = width;
    session.height = height;
    session.fps = fps;
    session.enable_sops = true;
    session.enable_hdr = false;
    session.use_vdd = use_vdd;
    session.custom_screen_mode = -1;
    return session;
  }
}  // namespace

TEST(DisplayParsedConfig, VirtualDisplayAdoptsClientModeUnderNoOperation) {
  const auto video = no_operation_config();

  for (const auto &[width, height, fps] : { std::tuple { 2560, 1440, 120 }, std::tuple { 3840, 2160, 90 }, std::tuple { 3840, 2160, 60 } }) {
    const auto session = client_session(width, height, fps, true);
    const auto parsed = display_device::make_parsed_config(video, session, true);

    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->use_vdd);
    EXPECT_TRUE(*parsed->use_vdd);
    ASSERT_TRUE(parsed->resolution);
    EXPECT_EQ(parsed->resolution->width, static_cast<unsigned int>(width));
    EXPECT_EQ(parsed->resolution->height, static_cast<unsigned int>(height));
    ASSERT_TRUE(parsed->refresh_rate);
    EXPECT_EQ(parsed->refresh_rate->numerator, static_cast<unsigned int>(fps));
    EXPECT_EQ(parsed->refresh_rate->denominator, 1u);
  }
}

TEST(DisplayParsedConfig, VirtualDisplayAdoptsClientModeWithoutOptimizeGameSettings) {
  const auto video = no_operation_config();
  auto session = client_session(2560, 1440, 120, true);
  session.enable_sops = false;

  const auto parsed = display_device::make_parsed_config(video, session, true);

  ASSERT_TRUE(parsed);
  ASSERT_TRUE(parsed->resolution);
  EXPECT_EQ(parsed->resolution->width, 2560u);
  EXPECT_EQ(parsed->resolution->height, 1440u);
  ASSERT_TRUE(parsed->refresh_rate);
  EXPECT_EQ(parsed->refresh_rate->numerator, 120u);
}

TEST(DisplayParsedConfig, PhysicalDisplayKeepsItsModeUnderNoOperation) {
  const auto video = no_operation_config();
  const auto session = client_session(1920, 1080, 60, false);

  const auto parsed = display_device::make_parsed_config(video, session, true);

  ASSERT_TRUE(parsed);
  ASSERT_TRUE(parsed->use_vdd);
  EXPECT_FALSE(*parsed->use_vdd);
  EXPECT_FALSE(parsed->resolution);
  EXPECT_FALSE(parsed->refresh_rate);
}

TEST(DisplayParsedConfig, VirtualDisplayKeepsAnInvalidResumeModeUnchanged) {
  const auto video = no_operation_config();
  const auto session = client_session(0, 0, 0, true);

  const auto parsed = display_device::make_parsed_config(video, session, false);

  ASSERT_TRUE(parsed);
  EXPECT_FALSE(parsed->resolution);
  EXPECT_FALSE(parsed->refresh_rate);
}

TEST(DisplayParsedConfig, VirtualDisplayKeepsAManualRefreshRate) {
  auto video = no_operation_config();
  video.refresh_rate_change = static_cast<int>(parsed_config_t::refresh_rate_change_e::manual);
  video.manual_refresh_rate = "59.94";
  const auto session = client_session(3840, 2160, 90, true);

  const auto parsed = display_device::make_parsed_config(video, session, true);

  ASSERT_TRUE(parsed);
  ASSERT_TRUE(parsed->resolution);
  EXPECT_EQ(parsed->resolution->width, 3840u);
  ASSERT_TRUE(parsed->refresh_rate);
  EXPECT_EQ(parsed->refresh_rate->numerator, 5994u);
  EXPECT_EQ(parsed->refresh_rate->denominator, 100u);
}
