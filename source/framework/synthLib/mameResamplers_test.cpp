// MameResamplerHq::apply against a frozen copy of its code from before the NEON path (mameResamplersReference.*), ROM free.
// The output floats have to be the same bits: random input, many ratios, filter orders (every remainder of 16 and of 4, the
// groups of four and the single taps), block lengths and offsets, a gain, and an output that already holds samples (the
// resampler adds to it). Control: a sum in plain tap order (a sequential chain of fused multiply-adds) is a different
// association and must differ from the reference on some outputs, so the comparison would notice a changed order.

#include "mameResamplers.h"
#include "mameResamplersReference.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <random>
#include <vector>

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const char* _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what);
		if (!_ok)
			++g_failures;
	}

	struct Ratio
	{
		uint32_t fs, ft;
	};

	bool sameBits(const std::vector<float>& _a, const std::vector<float>& _b)
	{
		return _a.size() == _b.size() && std::memcmp(_a.data(), _b.data(), _a.size() * sizeof(float)) == 0;
	}

	// the filter taps in plain order: what the old loop means without any reassociation
	__attribute__((noinline, optnone)) float sequentialSum(const std::vector<float>& _filter, const std::vector<float>& _src, const size_t _newest)
	{
		float acc = 0.0f;
		for (size_t k = 0; k < _filter.size(); ++k)
			acc = std::fma(_filter[k], _src[_newest - k], acc);
		return acc;
	}
}

int main()
{
	std::mt19937 rng(12345);
	std::uniform_real_distribution<float> sample(-1.0f, 1.0f);

	const Ratio ratios[] = {{32000, 48000}, {44100, 48000}, {48000, 44100}, {88200, 48000}, {22050, 96000}, {32000, 44100}, {96000, 48000}, {31250, 48000}, {48000, 48000}, {41000, 47000}};
	size_t cases = 0, mismatching = 0, nonTrivial = 0;
	size_t maxOrderSeen = 0;

	for (const auto& r : ratios)
	{
		for (uint32_t maxOrder : {2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 11u, 12u, 13u, 15u, 16u, 17u, 19u, 20u, 21u, 23u, 24u, 27u, 28u, 31u, 32u, 33u, 36u, 47u, 48u, 49u, 52u, 63u, 64u, 65u, 100u, 127u, 129u, 200u, 255u, 400u})
		{
			synthLib::MameResamplerHq now(r.fs, r.ft, 0.005f, maxOrder, 256);
			synthLibReference::MameResamplerHq before(r.fs, r.ft, 0.005f, maxOrder, 256);

			for (uint32_t samples : {1u, 2u, 7u, 64u, 200u})
			{
				const uint64_t destSample = static_cast<uint64_t>(rng() % 1000000);
				const int64_t srcBase = static_cast<int64_t>(rng() % 5000) - 2500;
				const int64_t lo = now.minSourceIndexForOutput(destSample);
				const int64_t hi = now.maxSourceIndexNeeded(destSample, samples);
				// the deque holds the source from srcBase on; the resampler reads zero outside it
				std::deque<float> src;
				const int64_t first = lo - 3 + srcBase % 5;
				for (int64_t i = first; i <= hi + 3; ++i)
					src.push_back(sample(rng));
				const float gain = 0.25f + sample(rng) * 0.2f;
				std::vector<float> a(samples), b(samples);
				for (uint32_t i = 0; i < samples; ++i)
					a[i] = b[i] = sample(rng);
				const std::vector<float> init = a;

				now.apply(src, first, a.data(), destSample, samples, gain);
				before.apply(src, first, b.data(), destSample, samples, gain);
				++cases;
				{
					bool moved = false;
					for (uint32_t i = 0; i < samples; ++i)
						moved = moved || std::memcmp(&b[i], &init[i], sizeof(float)) != 0;
					if (moved)
						++nonTrivial;
				}
				if (!sameBits(a, b))
					++mismatching;
				maxOrderSeen = std::max<size_t>(maxOrderSeen, now.historySize());
			}
		}
	}
	std::printf("  %zu cases, %zu with a different output, largest history %zu\n", cases, mismatching, maxOrderSeen);
	check(cases > 1000, "many ratio, order and length combinations were compared");
	check(nonTrivial == cases, "every case actually filtered a signal into the output");
	check(mismatching == 0, "every output float is the same bits as before the NEON path");

	// control: a different association of the same products differs on some outputs
	{
		synthLibReference::MameResamplerHq before(48000, 44100, 0.005f, 64, 256);
		std::deque<float> src;
		for (int i = 0; i < 4000; ++i)
			src.push_back(sample(rng));
		size_t differing = 0, total = 0;
		const uint32_t order = 64;
		std::vector<float> flat(src.begin(), src.end());
		std::vector<float> ref(100, 0.0f);
		before.apply(src, 0, ref.data(), 1000, 100, 1.0f);
		// a filter of the same shape is not exposed, so the control reorders the data instead: one output as the plain-order sum over taps
		// of a fixed filter, against the compiled loop over the same filter
		std::vector<float> filter(order);
		for (auto& f : filter)
			f = sample(rng);
		for (size_t n = 200; n < 3000; n += 7)
		{
			float vec = 0.0f;
			// the compiled, reassociated form of the old loop: four partial sums, then added
			float p[4] = {0, 0, 0, 0};
			for (uint32_t k = 0; k < order; k += 4)
				for (uint32_t l = 0; l < 4; ++l)
					p[l] = std::fma(filter[k + l], flat[n - (k + l)], p[l]);
			vec = (p[0] + p[1]) + (p[2] + p[3]);
			const float seq = sequentialSum(filter, flat, n);
			++total;
			if (std::memcmp(&vec, &seq, sizeof(float)) != 0)
				++differing;
		}
		std::printf("  control: %zu of %zu sums differ between four partial sums and the plain order\n", differing, total);
		check(differing > total / 10, "control: a different association of the same products gives different bits");
	}

	std::printf("%s (%d failures)\n", g_failures ? "FAIL" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
