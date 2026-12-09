#include "audioLevels.h"

#include <algorithm>
#include <cmath>


namespace pluginLib
{
	void AudioLevels::process(const float* const* _channels, const int _numChannels, const int _numSamples, const double _sampleRate)
	{
		const auto channels = static_cast<uint32_t>(std::clamp(_numChannels, 0, static_cast<int>(MaxChannels)));
		m_channelCount.store(channels, std::memory_order_relaxed);

		if (!m_enabled.load(std::memory_order_relaxed) || _numSamples <= 0 || _sampleRate <= 0.0)
			return;

		const auto seconds = static_cast<double>(_numSamples) / _sampleRate;
		const auto peakFall = static_cast<float>(std::pow(10.0, -seconds / 1.5));		// -20 dB in 1.5 s
		const auto rmsCoeff = static_cast<float>(1.0 - std::exp(-seconds / 0.3));		// 300 ms

		for (uint32_t ch = 0; ch < channels; ++ch)
		{
			const auto* samples = _channels[ch];
			float peak = 0.0f;
			double sum = 0.0;
			for (int i = 0; i < _numSamples; ++i)
			{
				const auto s = samples[i];
				peak = std::max(peak, std::abs(s));
				sum += s * s;
			}
			const auto rms = static_cast<float>(std::sqrt(sum / _numSamples));

			m_peak[ch].store(std::max(peak, m_peak[ch].load(std::memory_order_relaxed) * peakFall), std::memory_order_relaxed);

			const auto ms = m_meanSquare[ch].load(std::memory_order_relaxed);
			m_meanSquare[ch].store(ms + (rms * rms - ms) * rmsCoeff, std::memory_order_relaxed);
		}
	}

	bool AudioLevels::getLevel(const uint32_t _channel, float& _peak, float& _rms)
	{
		m_enabled.store(true, std::memory_order_relaxed);

		if (_channel >= getChannelCount())
			return false;

		_peak = m_peak[_channel].load(std::memory_order_relaxed);
		_rms = std::sqrt(m_meanSquare[_channel].load(std::memory_order_relaxed));
		return true;
	}

	void AudioLevels::stop()
	{
		m_enabled.store(false, std::memory_order_relaxed);

		// the next reader starts from silence, not from where the previous one left off
		for (uint32_t ch = 0; ch < MaxChannels; ++ch)
		{
			m_peak[ch].store(0.0f, std::memory_order_relaxed);
			m_meanSquare[ch].store(0.0f, std::memory_order_relaxed);
		}
	}
}
