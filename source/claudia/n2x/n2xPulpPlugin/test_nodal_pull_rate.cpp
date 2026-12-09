// NodalPullRate: live cadences (steady, jittered, split into back-to-back
// sub-calls) never read as fast; a back-to-back bounce does, and a return to
// real time clears it.

#include "nodal_pull_rate.hpp"

#include <cstdio>
#include <random>

using namespace pulp_importer_native_nodal;
using Clock = NodalPullRate::Clock;
using us = std::chrono::microseconds;

#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::fprintf(stderr, "pull rate failure %d: %s\n", __LINE__, #x);         \
      return 1;                                                                \
    }                                                                          \
  } while (false)

int main() {
  constexpr double kRate = 44100.0;
  const auto block_us = us(11610);  // 512 frames at 44.1 kHz
  const auto t0 = Clock::time_point{} + std::chrono::seconds(100);
  {
    NodalPullRate rate;
    auto t = t0;
    for (int i = 0; i < 1000; ++i, t += block_us) CHECK(!rate.observe(512, kRate, t));
  }
  {
    // Jitter up to +/-40% of a period around a real-time schedule.
    NodalPullRate rate;
    std::mt19937 rng(7);
    std::uniform_int_distribution<int> jitter(-4600, 4600);
    for (int i = 0; i < 5000; ++i)
      CHECK(!rate.observe(512, kRate, t0 + block_us * i + us(jitter(rng))));
  }
  {
    // A host that splits each 2048-frame device cycle into four 512-frame
    // calls delivered back to back still averages to real time over the
    // 8-call window (at most ~1.75x), so it stays live. A host that splits a
    // cycle into eight or more calls does read as fast inside the burst; the
    // wait that enables blocks only on a genuinely unfinished block, which is
    // what the original's inline emulator does on every call.
    NodalPullRate rate;
    const auto cycle = us(46440);  // 2048 frames
    for (int c = 0; c < 500; ++c)
      for (int k = 0; k < 4; ++k)
        CHECK(!rate.observe(512, kRate, t0 + cycle * c + us(5 * k)));
  }
  {
    // A bounce: calls 20 us apart. Fast once the window fills, and it stays
    // fast; then real time again clears it within one window.
    NodalPullRate rate;
    auto t = t0;
    int first_fast = -1;
    for (int i = 0; i < 100; ++i, t += us(20))
      if (rate.observe(512, kRate, t) && first_fast < 0) first_fast = i;
    CHECK(first_fast == int(NodalPullRate::kWindow) - 1);
    CHECK(rate.fast());
    int cleared = -1;
    for (int i = 0; i < 50; ++i) {
      t += block_us;
      if (!rate.observe(512, kRate, t) && cleared < 0) cleared = i;
    }
    CHECK(cleared >= 0 && cleared < int(NodalPullRate::kWindow));
    CHECK(!rate.fast());
  }
  {
    // Hysteresis: 1.5x real time neither enters from live nor leaves fast.
    NodalPullRate live, fast;
    auto t = t0;
    for (int i = 0; i < 20; ++i, t += us(20)) fast.observe(512, kRate, t);
    CHECK(fast.fast());
    const auto quick = us(11610 * 2 / 3);
    auto u = t0;
    for (int i = 0; i < 200; ++i, u += quick, t += quick) {
      CHECK(!live.observe(512, kRate, u));
      CHECK(fast.observe(512, kRate, t));
    }
  }
  {
    NodalPullRate rate;
    auto t = t0;
    for (int i = 0; i < 20; ++i, t += us(20)) rate.observe(512, kRate, t);
    rate.reset();
    CHECK(!rate.fast());
  }
  std::puts("NODAL_PULL_RATE_PASS steady jitter split bounce hysteresis reset");
  return 0;
}
