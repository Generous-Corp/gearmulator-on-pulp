// The limiter zeroes a NaN or infinity at its input. This test is built with the flags the products are (-Ofast, whose
// finite-math assumption turns std::isfinite into a constant), so it checks the guard as shipped; stereoPeakLimiter_test
// needs -fno-finite-math-only for its numeric checks and cannot.

#include "synthLib/stereoPeakLimiter.h"
#include "baseLib/os.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
	int g_failures = 0;

	void check(const bool ok, const char* what)
	{
		std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
		if(!ok)
			++g_failures;
	}

	// The samples go in and out through memory as bits: under -ffinite-math-only a float returned from a function or
	// compared is assumed finite, so a NaN made or tested that way is not the NaN the limiter receives from a device.
	void put(float* sample, const std::uint32_t bits) { std::memcpy(sample, &bits, sizeof(bits)); }

	// out of line: with the samples known, the compiler would fold a NaN through the limiter's arithmetic, which
	// -ffinite-math-only lets it treat as impossible; the limiter has to meet them as it does from a device's buffer
	__attribute__((noinline)) void process(synthLib::StereoPeakLimiter& limiter, float* left, float* right, const size_t count = 1)
	{
		limiter.process(left, right, count, true);
	}

	// The limiter as it was before the guard changed, the guard left out: for finite input the guard does nothing, so
	// this is the old function's output. Its arithmetic is copied from stereoPeakLimiter.h.
	struct ReferenceLimiter
	{
		double gain = 1;
		double release = 0;
		void prepare(const double rate) { release = std::exp(-1.0 / (0.1 * std::max(1.0, rate))); gain = 1; }
		void process(float* left, float* right, const size_t count)
		{
			for(size_t i = 0; i < count; ++i)
			{
				const auto peak = std::max(std::abs(left[i]), std::abs(right[i]));
				const double target = peak > synthLib::StereoPeakLimiter::Ceiling ? synthLib::StereoPeakLimiter::Ceiling / static_cast<double>(peak) : 1;
				gain = std::min(target, 1 - (1 - gain) * release);
				if(gain > 0.999999 && target == 1) gain = 1;
				left[i] *= static_cast<float>(gain);
				right[i] *= static_cast<float>(gain);
			}
		}
	};

	std::uint32_t bitsOf(const float* sample)
	{
		std::uint32_t bits;
		std::memcpy(&bits, sample, sizeof(bits));
		return bits;
	}
}

int main()
{
	baseLib::disableErrorDialogs();

	using synthLib::StereoPeakLimiter;
	const std::uint32_t nonFinite[] = {0x7f800000u, 0xff800000u, 0x7fc00000u, 0xffc00001u, 0x7f800001u};
	bool left = true, right = true;
	for(const auto bits : nonFinite)
	{
		StereoPeakLimiter limiter;
		float l[1], r[1];
		limiter.prepare(48000);
		put(l, bits);
		r[0] = 0.25f;
		process(limiter, l, r);
		left = left && bitsOf(l) == 0 && r[0] == 0.25f;

		limiter.prepare(48000);
		l[0] = 0.25f;
		put(r, bits);
		process(limiter, l, r);
		right = right && l[0] == 0.25f && bitsOf(r) == 0;
	}
	check(left, "a NaN or infinity on the left comes out as 0 and leaves the right alone");
	check(right, "a NaN or infinity on the right comes out as 0 and leaves the left alone");

	// controls: a very large finite sample is limited to the ceiling, not zeroed (1e30 gives a gain that is a normal float: the
	// largest float would give a denormal gain, which a build with flush-to-zero, as gcc's -Ofast has on aarch64, turns into 0);
	// audio below the ceiling is unchanged
	StereoPeakLimiter limiter;
	limiter.prepare(48000);
	float l[1], r[1];
	l[0] = 1.0e30f;
	r[0] = 0.1f;
	process(limiter, l, r);
	check(l[0] > 0 && l[0] <= StereoPeakLimiter::Ceiling + 1e-7f, "control: a very large finite sample is limited, not zeroed");
	limiter.prepare(48000);
	l[0] = 0.5f;
	r[0] = -0.5f;
	process(limiter, l, r);
	check(l[0] == 0.5f && r[0] == -0.5f, "control: audio below the ceiling is unchanged");

	// finite input: output equals the reference byte for byte, over fixed buffers at three rates and four block sizes,
	// with samples far over the ceiling and near the float maximum
	{
		std::uint32_t seed = 12345;
		const auto next = [&seed] { seed = seed * 1664525u + 1013904223u; return static_cast<int>(seed >> 8) - 8388608; };
		bool same = true;
		for(const int rate : {44100, 48000, 96000})
			for(const size_t block : {size_t{1}, size_t{64}, size_t{127}, size_t{512}})
			{
				StereoPeakLimiter limiter;
				ReferenceLimiter reference;
				limiter.prepare(rate);
				reference.prepare(rate);
				std::vector<float> a(block), b(block), c(block), d(block);
				for(int rep = 0; rep < 1000; ++rep)
				{
					const float gainStep = rep % 7 == 0 ? 6.0f : 0.7f;
					for(size_t i = 0; i < block; ++i)
					{
						a[i] = static_cast<float>(next()) / 8388608.0f * gainStep;
						b[i] = static_cast<float>(next()) / 8388608.0f * gainStep * 0.5f;
						if(rep % 11 == 0 && i == 3 % block)
						{
							a[i] = 3.0e38f;
							b[i] = -3.0e38f;
						}
					}
					c = a;
					d = b;
					process(limiter, a.data(), b.data(), block);
					reference.process(c.data(), d.data(), block);
					same = same && std::memcmp(a.data(), c.data(), block * sizeof(float)) == 0 && std::memcmp(b.data(), d.data(), block * sizeof(float)) == 0;
				}
			}
		check(same, "finite input: the output equals the unguarded limiter byte for byte");

		// control: a reference at another sample rate differs, so the comparison can see a change in the output
		StereoPeakLimiter limiter;
		ReferenceLimiter other;
		limiter.prepare(48000);
		other.prepare(44100);
		std::vector<float> a(512), b(512), c, d;
		for(size_t i = 0; i < a.size(); ++i)
		{
			a[i] = 2.0f * static_cast<float>(next()) / 8388608.0f;
			b[i] = 0.1f * a[i];
		}
		c = a;
		d = b;
		process(limiter, a.data(), b.data(), a.size());
		other.process(c.data(), d.data(), c.size());
		check(std::memcmp(a.data(), c.data(), a.size() * sizeof(float)) != 0, "control: a limiter at another sample rate gives other output");
	}

	std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
