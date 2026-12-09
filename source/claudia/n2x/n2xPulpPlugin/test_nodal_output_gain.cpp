// NodalOutputGain: a gain step ramps without a zipper, block size does not
// change the result, the range is clamped, and a state restore applies
// without a ramp.

#include "nodal_output_gain.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace pulp_importer_native_nodal;

#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::fprintf(stderr, "output gain failure %d: %s\n", __LINE__, #x);       \
      return 1;                                                                \
    }                                                                          \
  } while (false)

namespace {
std::vector<float> run(NodalOutputGain& gain, std::size_t frames, std::size_t block, float input) {
  std::vector<float> left(frames, input), right(frames, input);
  for (std::size_t offset = 0; offset < frames; offset += block) {
    const auto n = std::min(block, frames - offset);
    float* channels[2] = {left.data() + offset, right.data() + offset};
    gain.process(channels, 2, n);
  }
  for (std::size_t i = 0; i < frames; ++i)
    if (left[i] != right[i]) return {};  // buses must ramp together
  return left;
}
}  // namespace

int main() {
  constexpr double kRate = 48000.0;
  const auto ramp = static_cast<std::size_t>(kRate * NodalOutputGain::kRampMs / 1000.0);
  {
    // Unity until told otherwise.
    NodalOutputGain gain;
    gain.prepare(kRate);
    const auto out = run(gain, 256, 64, 0.5f);
    CHECK(!out.empty() && out.front() == 0.5f && out.back() == 0.5f);
  }
  {
    // A +6 dB step: no sample-to-sample jump larger than the ramp step, a
    // monotonic rise, and the exact target after the ramp.
    NodalOutputGain gain;
    gain.prepare(kRate);
    run(gain, 128, 128, 0.5f);
    gain.set_target_db(6.0f);
    const auto out = run(gain, ramp * 2, 64, 0.5f);
    CHECK(!out.empty());
    const float target = 0.5f * NodalOutputGain::db_to_linear(6.0f);
    const float max_step = (target - 0.5f) / static_cast<float>(ramp) * 1.01f;
    CHECK(out.front() > 0.5f && out.front() - 0.5f <= max_step);
    for (std::size_t i = 1; i < out.size(); ++i) {
      CHECK(out[i] >= out[i - 1]);
      CHECK(out[i] - out[i - 1] <= max_step);
    }
    CHECK(std::fabs(out[ramp - 1] - target) < 1e-6f);
    CHECK(out.back() == target);
    // The negative control: an unsmoothed multiply would jump the whole
    // difference in one sample, far more than the ramp allows.
    CHECK(target - 0.5f > 100 * max_step);
  }
  {
    // Block size does not change the ramp.
    NodalOutputGain a, b;
    a.prepare(kRate);
    b.prepare(kRate);
    a.set_target_db(-12.0f);
    b.set_target_db(-12.0f);
    const auto one = run(a, ramp + 300, ramp + 300, 0.25f);
    const auto many = run(b, ramp + 300, 37, 0.25f);
    CHECK(one == many);
  }
  {
    // Clamp, NaN ignored, restore without a ramp.
    NodalOutputGain gain;
    gain.prepare(kRate);
    gain.set_target_db(40.0f);
    CHECK(std::fabs(gain.target_db() - 24.0f) < 1e-3f);
    gain.set_target_db(-80.0f);
    CHECK(std::fabs(gain.target_db() + 24.0f) < 1e-3f);
    gain.set_target_db(std::nanf(""));
    CHECK(std::fabs(gain.target_db() + 24.0f) < 1e-3f);
    gain.restore_linear(2.0f);
    const auto out = run(gain, 64, 64, 0.5f);
    CHECK(!out.empty() && out.front() == 1.0f && out.back() == 1.0f);
    gain.restore_linear(1000.0f);
    CHECK(std::fabs(gain.target_db() - 24.0f) < 1e-3f);
  }
  std::puts("NODAL_OUTPUT_GAIN_PASS unity step-ramp block-invariant clamp restore");
  return 0;
}
