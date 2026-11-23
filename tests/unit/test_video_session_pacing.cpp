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

  /// The encode rate once the pacer has measured the capture rate (the first second is left out).
  double
  rate(const std::vector<encoded_t> &encoded) {
    const auto warm = time_point {} + 1h + 1s;
    std::vector<encoded_t> settled;
    for (const auto &e : encoded) {
      if (e.at >= warm) settled.push_back(e);
    }
    if (settled.size() < 2) return 0.0;
    const auto span = std::chrono::duration<double>(settled.back().at - settled.front().at).count();
    return (settled.size() - 1) / span;
  }

  /// Feed `count` captures `period` apart from `start` and encode every due one; returns the time after the last.
  time_point
  feed(session_frame_pacer_t &pacer, time_point start, std::chrono::nanoseconds period, int count) {
    auto at = start;
    for (int i = 0; i < count; ++i, at += period) {
      pacer.on_arrival(at);
      if (pacer.due(at)) pacer.on_encoded(at, false);
    }
    return at;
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
  // A 240 Hz capture: faster than the session, pacing engages.
  auto now = feed(pacer, start, 4166667ns, 120);
  ASSERT_TRUE(pacer.capture_faster());
  pacer.on_encoded(now);
  pacer.set_fps(30.0);
  EXPECT_TRUE(pacer.capture_faster());
  pacer.on_encoded(now + 8ms);  // the slot set at 120 fps
  // The next slot is one 30 fps interval later.
  EXPECT_FALSE(pacer.due(now + 8ms + 20ms));
  EXPECT_TRUE(pacer.due(now + 8ms + 33ms));
  pacer.set_fps(0.0);
  EXPECT_FALSE(pacer.capture_faster());
  EXPECT_TRUE(pacer.due(now + 9ms));
}

// M1: a session at or above the capture rate is never held, whatever the jitter (solo 2K120 / 4K90 / 4K60, or the
// primary next to a slower spectator).
TEST(SessionFramePacer, SessionAtCaptureRateIsNeverHeld) {
  for (const double fps : { 120.0, 90.0, 60.0 }) {
    // Jitter beyond the old quarter-interval tolerance (2.08 ms at 120 fps).
    for (const auto jitter : { 0ns, 1000000ns, 3000000ns }) {
      const auto encoded = simulate(fps, fps, 5.0, jitter);
      EXPECT_EQ(encoded.size(), static_cast<std::size_t>(5.0 * fps)) << fps << " fps, jitter " << jitter.count();
      EXPECT_LT(max_latency(encoded, fps), jitter + 1ms) << fps << " fps, jitter " << jitter.count();
    }
  }
}

TEST(SessionFramePacer, SessionFasterThanCaptureIsNeverHeld) {
  // A 120 fps primary on a capture that runs at the 60 fps of the game.
  const auto encoded = simulate(60.0, 120.0, 5.0, 3ms);
  EXPECT_EQ(encoded.size(), static_cast<std::size_t>(5.0 * 60.0));
  EXPECT_LT(max_latency(encoded, 60.0), 4ms);
}

TEST(SessionFramePacer, EqualRateCaptureDoesNotEngage) {
  session_frame_pacer_t pacer(120.0);
  feed(pacer, time_point {} + 1h, 8333333ns, 600);
  ASSERT_TRUE(pacer.capture_fps());
  EXPECT_NEAR(*pacer.capture_fps(), 120.0, 1.0);
  EXPECT_FALSE(pacer.capture_faster());
}

TEST(SessionFramePacer, BurstAfterStallDoesNotEngage) {
  // A solo 120 fps session: the capture stalls for 40 ms, then delivers the late frames 0.5 ms apart.
  session_frame_pacer_t pacer(120.0);
  auto now = feed(pacer, time_point {} + 1h, 8333333ns, 120);
  for (int round = 0; round < 10; ++round) {
    now += 40ms;
    for (int i = 0; i < 5; ++i, now += 500us) {
      pacer.on_arrival(now);
      EXPECT_TRUE(pacer.due(now));
      pacer.on_encoded(now, false);
    }
    now = feed(pacer, now, 8333333ns, 30);
  }
  EXPECT_FALSE(pacer.capture_faster());
}

TEST(SessionFramePacer, FasterCaptureEngagesAndSlowingDownDisengages) {
  session_frame_pacer_t pacer(60.0);
  auto now = feed(pacer, time_point {} + 1h, 8333333ns, 120);  // 120 Hz
  EXPECT_TRUE(pacer.capture_faster());
  now = feed(pacer, now, 16666667ns, 60);  // the game drops to 60
  EXPECT_FALSE(pacer.capture_faster());
}

TEST(SessionFramePacer, OnlyFreshCapturesTakeASlot) {
  EXPECT_TRUE(session_frame_pacer_t::takes_slot(true, false));
  EXPECT_FALSE(session_frame_pacer_t::takes_slot(true, true));  // a replayed capture
  EXPECT_FALSE(session_frame_pacer_t::takes_slot(false, false));  // a repeat (no new capture)
}

// M1: a repeat encoded while the game hitches does not delay the first fresh frame after the hitch.
TEST(SessionFramePacer, RepeatDuringHitchDoesNotDelayTheNextFreshFrame) {
  session_frame_pacer_t pacer(60.0);
  auto now = feed(pacer, time_point {} + 1h, 8333333ns, 120);  // a 60 fps spectator on a 120 Hz capture
  ASSERT_TRUE(pacer.capture_faster());
  const auto last_slot = pacer.deadline();
  // The game hitches: no capture for 30 ms; the minimum frame rate encodes a repeat 20 ms in.
  const auto repeat_at = now + 20ms;
  if (session_frame_pacer_t::takes_slot(false, false)) pacer.on_encoded(repeat_at, false);
  EXPECT_EQ(pacer.deadline(), last_slot);
  // The first fresh capture after the hitch, 3 ms after the repeat, is encoded at once.
  const auto fresh = repeat_at + 3ms;
  pacer.on_arrival(fresh);
  EXPECT_TRUE(pacer.due(fresh));

  // Had the repeat taken the slot, the fresh capture would have been held for most of an interval.
  session_frame_pacer_t wrong(60.0);
  now = feed(wrong, time_point {} + 1h, 8333333ns, 120);
  ASSERT_TRUE(wrong.capture_faster());
  wrong.on_encoded(now + 20ms, false);
  wrong.on_arrival(now + 23ms);
  EXPECT_FALSE(wrong.due(now + 23ms));
}
