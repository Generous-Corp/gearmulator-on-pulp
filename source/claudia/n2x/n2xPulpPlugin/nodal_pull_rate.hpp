#pragma once

// Detects a host that pulls audio faster than real time.
//
// The emulator runs on a worker, and a live callback consumes whatever block
// the worker has finished, never waiting for it. A host that renders faster
// than real time (a bounce or freeze) WITHOUT setting the offline-render
// property would therefore receive silence: the worker cannot keep up with
// calls arriving back to back. The original renders the emulator inline, so
// it simply takes longer per call. When the recent calls delivered audio
// faster than real time, the callback may wait for the worker the same way
// it does for an offline render.
//
// The decision covers the last kWindow calls, so a host that splits one
// device cycle into several back-to-back calls still averages to real time
// across cycles. Hysteresis keeps a bounce from flapping: enter above 2x real
// time, leave below 1.25x. Realtime safe: arithmetic on a fixed ring.

#include <array>
#include <chrono>
#include <cstddef>

namespace pulp_importer_native_nodal {

class NodalPullRate final {
public:
  using Clock = std::chrono::steady_clock;
  static constexpr std::size_t kWindow = 8;
  static constexpr double kEnter = 2.0;
  static constexpr double kLeave = 1.25;

  // Records one callback of `frames` at `sample_rate` that started at `now`
  // and returns whether the host is currently pulling faster than real time.
  bool observe(std::size_t frames, double sample_rate, Clock::time_point now) noexcept {
    calls_[next_ % kWindow] = {now, frames};
    ++next_;
    if (next_ < kWindow || sample_rate <= 0.0) return fast_;
    const auto& oldest = calls_[next_ % kWindow];
    std::size_t newer_frames = 0;
    for (std::size_t i = 1; i < kWindow; ++i)
      newer_frames += calls_[(next_ + i) % kWindow].frames;
    const double audio_s = static_cast<double>(newer_frames) / sample_rate;
    const double wall_s = std::chrono::duration<double>(now - oldest.time).count();
    const double speed = wall_s > 0.0 ? audio_s / wall_s : kEnter * 1000.0;
    fast_ = fast_ ? speed >= kLeave : speed > kEnter;
    return fast_;
  }

  bool fast() const noexcept { return fast_; }
  void reset() noexcept { next_ = 0; fast_ = false; }

private:
  struct Call { Clock::time_point time{}; std::size_t frames = 0; };
  std::array<Call, kWindow> calls_{};
  std::size_t next_ = 0;
  bool fast_ = false;
};

}  // namespace pulp_importer_native_nodal
