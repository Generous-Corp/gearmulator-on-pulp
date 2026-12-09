#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace synthLib
{
	// Stereo-linked sample-peak limiter: immediate attack and 100 ms release.
	// It adds no latency; it does not estimate inter-sample peaks.
	class StereoPeakLimiter
	{
	public:
		static constexpr float Ceiling = 0.98f;

		void prepare(double sampleRate)
		{
			m_release = std::exp(-1.0 / (0.1 * std::max(1.0, sampleRate)));
			m_gain = 1;
		}

		void process(float* left, float* right, size_t count, bool enabled)
		{
			if(!enabled) { m_gain = 1; return; }
			for(size_t i = 0; i < count; ++i)
			{
				clearNonFinite(left[i]);
				clearNonFinite(right[i]);
				const auto peak = std::max(std::abs(left[i]), std::abs(right[i]));
				const double target = peak > Ceiling ? Ceiling / static_cast<double>(peak) : 1;
				m_gain = std::min(target, 1 - (1 - m_gain) * m_release);
				if(m_gain > 0.999999 && target == 1) m_gain = 1;
				left[i] *= static_cast<float>(m_gain);
				right[i] *= static_cast<float>(m_gain);
			}
		}

	private:
		// Zeroes a NaN or an infinity (an all-ones exponent). Done on the sample's bits, in memory: under
		// -ffinite-math-only (-Ofast) std::isfinite is a constant, and a test on the float's value is dropped
		// because the arithmetic below it may assume the value finite.
		static void clearNonFinite(float& sample)
		{
			std::uint32_t bits;
			std::memcpy(&bits, &sample, sizeof(bits));
			if((bits & 0x7f800000u) == 0x7f800000u)
			{
				bits = 0;
				std::memcpy(&sample, &bits, sizeof(bits));
			}
		}

		double m_gain = 1;
		double m_release = std::exp(-1.0 / 4410.0);
	};
}
