/**
 * @file tests/unit/test_video_session_pacing.cpp
 * @brief Tests for the per-session encode pacer (src/video_session_pacing.h).
 */
#include "src/video_session_pacing.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

using namespace std::chrono_literals;
using video::session_frame_pacer_t;
using clock_type = session_frame_pacer_t::clock;
using time_point = session_frame_pacer_t::time_point;

namespace {
  struct encoded_t {
    time_point at;
    std::size_t frame;  ///< index of the captured frame that was encoded
  };

  /**
   * Feed captures at `capture_fps` (with optional per-frame jitter) for `seconds` and replay the
   * encode_run rule: a due frame is encoded at once; an early one is held until the slot, a newer
   * capture replaces it, and a newer capture that is due ends the hold at its arrival.
   */
  std::vector<encoded_t>
  simulate(double capture_fps, double session_fps, double seconds, std::chrono::nanoseconds jitter = {}) {
    session_frame_pacer_t pacer(session_fps);
    const auto start = time_point {} + 1h;
    const auto period = std::chrono::nanoseconds { static_cast<std::int64_t>(1e9 / capture_fps) };
    const auto frames = static_cast<std::size_t>(seconds * capture_fps);

    std::vector<encoded_t> encoded;
    std::optional<std::size_t> held;
    time_point held_arrival {};
    for (std::size_t i = 0; i < frames; ++i) {
      const auto arrival = start + period * static_cast<std::int64_t>(i) + ((i % 2) ? jitter : -jitter);
      // A held frame whose release time passes before this capture arrives is encoded then.
      if (held && pacer.release_time(held_arrival) <= arrival) {
        const auto at = pacer.release_time(held_arrival);
        encoded.push_back({ at, *held });
        pacer.on_encoded(at, true);
        held.reset();
      }
      pacer.on_arrival(arrival);
      if (pacer.due(arrival)) {
        encoded.push_back({ arrival, i });
        pacer.on_encoded(arrival, false);
        held.reset();
      }
      else {
        held = i;  // replaces an older held frame
        held_arrival = arrival;
      }
    }
    return encoded;
  }

  double
  rate(const std::vector<encoded_t> &encoded) {
    if (encoded.size() < 2) return 0.0;
    const auto span = std::chrono::duration<double>(encoded.back().at - encoded.front().at).count();
    return (encoded.size() - 1) / span;
  }

  std::chrono::nanoseconds
  max_latency(const std::vector<encoded_t> &encoded, double capture_fps) {
    const auto period = std::chrono::nanoseconds { static_cast<std::int64_t>(1e9 / capture_fps) };
    const auto start = time_point {} + 1h;
    std::chrono::nanoseconds worst {};
    for (const auto &e : encoded) {
      const auto arrival = start + period * static_cast<std::int64_t>(e.frame);
      worst = std::max(worst, std::chrono::duration_cast<std::chrono::nanoseconds>(e.at - arrival));
    }
    return worst;
  }
}  // namespace

TEST(SessionFramePacer, DisabledIsAlwaysDue) {
  session_frame_pacer_t pacer(0.0);
  EXPECT_FALSE(pacer.enabled());
  const auto now = time_point { clock_type::now().time_since_epoch() };
  pacer.on_encoded(now);
  EXPECT_TRUE(pacer.due(now));
}

TEST(SessionFramePacer, FirstFrameIsDue) {
  session_frame_pacer_t pacer(60.0);
  EXPECT_TRUE(pacer.due(time_point { clock_type::now().time_since_epoch() }));
}

TEST(SessionFramePacer, Capture120Session60EncodesEveryOtherFrameWithoutDelay) {
  const auto encoded = simulate(120.0, 60.0, 5.0);
  EXPECT_NEAR(rate(encoded), 60.0, 0.5);
  // The on-slot capture arrives exactly at its slot: no frame waits.
  EXPECT_LT(max_latency(encoded, 120.0), 1ms);
}

TEST(SessionFramePacer, Capture90Session60KeepsSixtyAndFreshFrames) {
  const auto encoded = simulate(90.0, 60.0, 5.0);
  EXPECT_NEAR(rate(encoded), 60.0, 0.5);
  // A held frame waits at most for its slot: under one capture interval.
  EXPECT_LT(max_latency(encoded, 90.0), std::chrono::nanoseconds { static_cast<std::int64_t>(1e9 / 90.0) });
}

TEST(SessionFramePacer, Capture144Session60) {
  const auto encoded = simulate(144.0, 60.0, 5.0);
  EXPECT_NEAR(rate(encoded), 60.0, 1.0);
  EXPECT_LT(max_latency(encoded, 144.0), std::chrono::nanoseconds { static_cast<std::int64_t>(1e9 / 144.0) });
}

TEST(SessionFramePacer, Capture120Session60WithJitterStillTakesTheOnSlotFrame) {
  const auto encoded = simulate(120.0, 60.0, 5.0, 1ms);
  EXPECT_NEAR(rate(encoded), 60.0, 0.5);
  EXPECT_LT(max_latency(encoded, 120.0), 2ms);
}

TEST(SessionFramePacer, Capture240Session90) {
  const auto encoded = simulate(240.0, 90.0, 5.0);
  EXPECT_NEAR(rate(encoded), 90.0, 1.5);
}

TEST(SessionFramePacer, SlightlySlowerDoubleRateCaptureKeepsFreshFrames) {
  // 119.88 Hz capture feeding a 60 fps session: the on-slot capture drifts late, the grid follows it.
  const auto encoded = simulate(120000.0 / 1001.0, 60.0, 30.0);
  EXPECT_LT(max_latency(encoded, 120000.0 / 1001.0), 1ms);
}

TEST(SessionFramePacer, EqualRatesWithJitterEncodeEveryFrame) {
  const auto encoded = simulate(60.0, 60.0, 5.0, 2ms);
  EXPECT_EQ(encoded.size(), static_cast<std::size_t>(5.0 * 60.0));
  EXPECT_LT(max_latency(encoded, 60.0), 2ms + 1ms);
}

TEST(SessionFramePacer, SlightlyFasterCaptureDoesNotDriftIntoHolding) {
  // 60.00 Hz display, 59.94 fps NTSC session: the capture is 0.1 % faster.
  const auto encoded = simulate(60.0, 60000.0 / 1001.0, 30.0);
  EXPECT_LT(max_latency(encoded, 60.0), 1ms);
  EXPECT_NEAR(rate(encoded), 60.0, 0.1);
}

TEST(SessionFramePacer, SlowerCaptureEncodesEveryFrame) {
  const auto encoded = simulate(60.0, 120.0, 5.0);
  EXPECT_EQ(encoded.size(), static_cast<std::size_t>(5.0 * 60.0));
  EXPECT_LT(max_latency(encoded, 60.0), 1ms);
}

TEST(SessionFramePacer, ModeratelyFasterCaptureIsCapped) {
  // A capture 30 % faster sits inside the tolerance window; the encode rate may not follow it.
  const auto encoded = simulate(78.0, 60.0, 10.0);
  EXPECT_LT(rate(encoded), 62.0);
}

TEST(SessionFramePacer, OutOfCadenceEncodeKeepsTheSlot) {
  session_frame_pacer_t pacer(60.0);
  const auto start = time_point {} + 1h;
  pacer.on_encoded(start);
  const auto slot = pacer.deadline();
  // A key frame forced 5 ms after the previous encode does not move the grid.
  pacer.on_encoded(start + 5ms);
  EXPECT_EQ(pacer.deadline(), slot);
}

TEST(SessionFramePacer, FallingBehindStartsANewGrid) {
  session_frame_pacer_t pacer(60.0);
  const auto start = time_point {} + 1h;
  pacer.on_encoded(start);
  const auto later = start + 500ms;
  EXPECT_TRUE(pacer.due(later));
  pacer.on_encoded(later);
  EXPECT_EQ(pacer.deadline(), later + pacer.interval());
}

TEST(SessionFramePacer, DynamicRateChangeTakesEffect) {
  session_frame_pacer_t pacer(120.0);
  const auto start = time_point {} + 1h;
  pacer.on_encoded(start);
  pacer.set_fps(30.0);
  pacer.on_encoded(start + 8ms);  // the slot set at 120 fps
  // The next slot is one 30 fps interval later.
  EXPECT_FALSE(pacer.due(start + 8ms + 20ms));
  EXPECT_TRUE(pacer.due(start + 8ms + 33ms));
  pacer.set_fps(0.0);
  EXPECT_TRUE(pacer.due(start + 9ms));
}
