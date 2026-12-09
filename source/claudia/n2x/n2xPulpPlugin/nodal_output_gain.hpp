#pragma once

// Output gain, -24..+24 dB, as the original's Settings slider (stored per
// instance in the GAIN state chunk as a linear factor). The original
// multiplies by the new gain at once; this ramps linearly to it over a fixed
// time so a slider move or automation never steps the waveform (no zipper).
//
// Threads: set_target_* from any thread (one atomic float); prepare() and
// process() on the audio thread only. process() is allocation- and lock-free.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>

namespace pulp_importer_native_nodal {

class NodalOutputGain final {
public:
  static constexpr float kMinDb = -24.0f;
  static constexpr float kMaxDb = 24.0f;
  static constexpr double kRampMs = 20.0;

  static float db_to_linear(float db) noexcept { return std::pow(10.0f, db / 20.0f); }
  static float linear_to_db(float gain) noexcept {
    return gain > 0.0f ? 20.0f * std::log10(gain) : kMinDb;
  }
  static float clamp_linear(float gain) noexcept {
    if (!(gain == gain)) return 1.0f;  // NaN
    return std::clamp(gain, db_to_linear(kMinDb), db_to_linear(kMaxDb));
  }

  // Audio thread, before the first process(): ramp length for this rate. The
  // current gain jumps to the target (a new stream has nothing to smooth).
  void prepare(double sample_rate) noexcept {
    ramp_samples_ = std::max<std::size_t>(1, static_cast<std::size_t>(sample_rate * kRampMs / 1000.0));
    current_ = target_.load(std::memory_order_acquire);
    remaining_ = 0;
  }

  // Ramped change (Settings slider, double-click reset).
  void set_target_db(float db) noexcept {
    if (!(db == db)) return;
    target_.store(clamp_linear(db_to_linear(std::clamp(db, kMinDb, kMaxDb))), std::memory_order_release);
  }
  // State restore: the value applies from the next block without a ramp.
  void restore_linear(float gain) noexcept {
    target_.store(clamp_linear(gain), std::memory_order_release);
    snap_.store(true, std::memory_order_release);
  }

  float target_linear() const noexcept { return target_.load(std::memory_order_acquire); }
  float target_db() const noexcept { return linear_to_db(target_linear()); }

  // Multiply `frames` samples of every channel by the (ramping) gain. All
  // channels share one ramp so the buses stay matched.
  void process(float* const* channels, std::size_t channel_count, std::size_t frames) noexcept {
    const float target = target_.load(std::memory_order_acquire);
    if (snap_.exchange(false, std::memory_order_acq_rel)) {
      current_ = target;
      remaining_ = 0;
    }
    if (target != ramp_target_) {
      ramp_target_ = target;
      remaining_ = ramp_samples_;
      step_ = (target - current_) / static_cast<float>(ramp_samples_);
    }
    std::size_t i = 0;
    for (; i < frames && remaining_ > 0; ++i) {
      current_ += step_;
      if (--remaining_ == 0) current_ = ramp_target_;
      for (std::size_t c = 0; c < channel_count; ++c)
        if (channels[c]) channels[c][i] *= current_;
    }
    if (i < frames && current_ != 1.0f)
      for (std::size_t c = 0; c < channel_count; ++c)
        if (channels[c])
          for (std::size_t k = i; k < frames; ++k) channels[c][k] *= current_;
  }

  float current_linear() const noexcept { return current_; }

private:
  std::atomic<float> target_{1.0f};
  std::atomic<bool> snap_{false};
  float current_ = 1.0f;
  float ramp_target_ = 1.0f;
  float step_ = 0.0f;
  std::size_t remaining_ = 0;
  std::size_t ramp_samples_ = 960;
};

}  // namespace pulp_importer_native_nodal
