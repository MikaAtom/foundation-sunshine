/**
 * @file src/video_session_pacing.h
 * @brief Paces one session's encoder to the session's own frame rate.
 *
 * Header only and free of host dependencies, so the rule has its own unit test.
 *
 * Sessions that share a display share its capture: the capture runs at the rate of the display (or of the game), and
 * every captured frame is handed to every session. A 60 fps spectator on a 120 Hz capture would otherwise encode 120
 * frames a second, burning NVENC time the primary needs and sending its client twice the frames it asked for. The
 * pacer keeps a grid of encode slots one session frame interval apart:
 *
 * - a frame that arrives at most a quarter interval before its slot (capture jitter) is encoded at once;
 * - an earlier frame is held, and a newer capture replaces it meanwhile, so an encode always uses the freshest
 *   picture. The held frame is released at its slot, or a little after it when the next capture is expected within
 *   the tolerance (so a 120 Hz capture feeding a 60 fps session encodes the on-slot capture, not the one before it);
 * - key frame requests, repeats and the first frame are never held (the caller decides);
 * - only fresh captures take a slot (takes_slot()): a repeat or replayed encode while the game hitches must not push
 *   the grid and delay the first fresh frame after the hitch.
 *
 * Pacing only engages while the capture is measured to run clearly faster than the session (capture_faster()): the
 * capture rate is counted over windows of capture_rate_window, and a session whose frame rate is at or above the
 * capture rate (a solo 2K120, 4K90 or 4K60 session on its own capture, or a 120 fps primary next to a 60 fps
 * spectator) never holds a frame, whatever the capture jitter. A burst of captures after a stall does not change the
 * count, so it does not engage pacing either.
 *
 * The grid follows the phase of the capture: a frame encoded early or late inside the tolerance moves the next slot
 * by an eighth of the offset, so a capture a hair faster or slower than the session never drifts into the hold
 * window, while a capture that is really faster cannot raise the encode rate by more than a few percent.
 */
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>

namespace video {

  class session_frame_pacer_t {
  public:
    using clock = std::chrono::steady_clock;
    using time_point = std::chrono::time_point<clock, std::chrono::nanoseconds>;

    /// A frame may arrive this share of the frame interval before its slot and still be encoded at once.
    static constexpr int early_tolerance_divisor = 4;
    /// How much of an inside-the-tolerance offset the grid follows.
    static constexpr int phase_follow_divisor = 8;
    /// The capture rate is counted over windows of (at least) this length.
    static constexpr std::chrono::milliseconds capture_rate_window { 250 };
    /// Pacing engages when the capture runs this much faster than the session (110 %) ...
    static constexpr double engage_ratio = 1.10;
    /// ... and disengages again when it runs less than this much faster (105 %).
    static constexpr double disengage_ratio = 1.05;

    /**
     * @brief Whether an encode takes a pacing slot (calls on_encoded()).
     *
     * Only an encode of a fresh capture does. A repeat (no new capture: the minimum frame rate keeping a static or
     * hitching picture alive) or a replayed capture (a joining session's first picture) is not paced and must not
     * push the grid: otherwise the first fresh capture after a game hitch would wait up to a whole interval.
     */
    [[nodiscard]] static constexpr bool
    takes_slot(bool has_new_frame, bool replayed_frame) noexcept {
      return has_new_frame && !replayed_frame;
    }

    explicit session_frame_pacer_t(double fps = 0.0) noexcept {
      set_fps(fps);
    }

    /// Change the target rate (dynamic FPS change). An unusable rate (outside 1-1000) disables pacing.
    void
    set_fps(double fps) noexcept {
      if (std::isfinite(fps) && fps >= 1.0 && fps <= 1000.0) {
        interval_ = std::chrono::nanoseconds { static_cast<std::int64_t>(1e9 / fps) };
      }
      else {
        interval_ = {};
        next_slot_.reset();
      }
      capture_period_.reset();
      capture_faster_ = enabled() && capture_fps_ && *capture_fps_ > this->fps() * engage_ratio;
    }

    /// The target rate, 0 when disabled.
    [[nodiscard]] double
    fps() const noexcept {
      return enabled() ? 1e9 / static_cast<double>(interval_.count()) : 0.0;
    }

    /// Whether the capture was measured to run clearly faster than this session: only then are frames held.
    [[nodiscard]] bool
    capture_faster() const noexcept {
      return capture_faster_;
    }

    /// The capture rate measured over the last complete window, once known.
    [[nodiscard]] std::optional<double>
    capture_fps() const noexcept {
      return capture_fps_;
    }

    [[nodiscard]] bool
    enabled() const noexcept {
      return interval_.count() > 0;
    }

    [[nodiscard]] std::chrono::nanoseconds
    interval() const noexcept {
      return interval_;
    }

    [[nodiscard]] std::chrono::nanoseconds
    tolerance() const noexcept {
      return interval_ / early_tolerance_divisor;
    }

    /// The estimated interval of captures that arrive faster than the session rate, once known.
    [[nodiscard]] std::optional<std::chrono::nanoseconds>
    capture_period() const noexcept {
      return capture_period_;
    }

    /**
     * @brief Record the arrival of a new (not replayed) capture.
     *
     * Counts the capture rate per window (capture_faster()) and learns the interval of captures that arrive faster
     * than the session rate (only gaps shorter than the session interval, for release_time()).
     */
    void
    on_arrival(time_point arrival) noexcept {
      if (last_arrival_ && enabled()) {
        const auto gap = arrival - *last_arrival_;
        if (gap.count() > 0 && gap < interval_) {
          capture_period_ = capture_period_ ? (*capture_period_ * 3 + gap) / 4 : gap;
        }
      }
      last_arrival_ = arrival;

      if (!window_start_) {
        window_start_ = arrival;
        window_captures_ = 0;
        return;
      }
      ++window_captures_;
      const auto span = arrival - *window_start_;
      if (span < capture_rate_window) return;
      capture_fps_ = static_cast<double>(window_captures_) * 1e9 / static_cast<double>(std::chrono::nanoseconds { span }.count());
      if (enabled()) {
        capture_faster_ = capture_faster_ ? *capture_fps_ >= fps() * disengage_ratio : *capture_fps_ > fps() * engage_ratio;
      }
      window_start_ = arrival;
      window_captures_ = 0;
    }

    /// Whether a frame arriving at `now` may be encoded at once; false means hold it until release_time().
    [[nodiscard]] bool
    due(time_point now) const noexcept {
      if (!enabled() || !next_slot_ || !capture_faster_) return true;
      return now + tolerance() >= *next_slot_;
    }

    /// The slot of the next encode (time_point::min() before the first encode).
    [[nodiscard]] time_point
    deadline() const noexcept {
      return next_slot_.value_or(time_point::min());
    }

    /**
     * @brief When a held frame that arrived at `held_arrival` is encoded if no due capture arrives first.
     *
     * At the slot, unless the next capture is expected after the slot but within the tolerance: then shortly after
     * that capture's expected arrival, so the on-slot capture is the one encoded.
     */
    [[nodiscard]] time_point
    release_time(time_point held_arrival) const noexcept {
      if (!enabled() || !next_slot_ || !capture_faster_) return held_arrival;
      const auto slot = *next_slot_;
      if (!capture_period_) return slot;
      const auto expected = held_arrival + *capture_period_;
      const auto margin = std::min(tolerance(), *capture_period_ / 4);
      // A capture expected well before the slot ends the hold by itself; one expected after the tolerance is not
      // worth waiting for.
      if (expected + margin <= slot || expected > slot + tolerance()) return slot;
      return std::min(expected + margin, slot + tolerance());
    }

    /**
     * @brief Record an encode at `now`.
     * @param held The frame was held for its slot (it arrived more than the tolerance early).
     */
    void
    on_encoded(time_point now, bool held = false) noexcept {
      if (!enabled()) {
        next_slot_.reset();
        return;
      }
      if (!next_slot_ || now >= *next_slot_ + interval_) {
        // The first frame, or the session fell a whole interval behind (idle, VRR, slow capture): start a new grid.
        next_slot_ = now + interval_;
        return;
      }
      if (now + tolerance() < *next_slot_) {
        // An encode out of cadence (key frame request, a hold cut short by shutdown): keep the slot.
        return;
      }
      auto next = *next_slot_ + interval_;
      if (!held) {
        // Follow the capture's phase: a frame encoded early pulls the grid in, a late one pushes it out.
        if (now < *next_slot_) {
          next -= (*next_slot_ - now) / phase_follow_divisor;
        }
        else {
          next += (now - *next_slot_) / phase_follow_divisor;
        }
      }
      next_slot_ = next;
    }

  private:
    std::chrono::nanoseconds interval_ {};
    std::optional<time_point> next_slot_;
    std::optional<time_point> last_arrival_;
    std::optional<std::chrono::nanoseconds> capture_period_;
    std::optional<time_point> window_start_;
    std::int64_t window_captures_ = 0;
    std::optional<double> capture_fps_;
    bool capture_faster_ = false;
  };

}  // namespace video
