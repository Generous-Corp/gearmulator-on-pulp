#include "hostAudioWorkgroup.h"

#include "synthLib/hostAudioWorkgroup.h"

#include "dsp56kBase/audioworkgroup.h"

#include <chrono>

namespace pluginLib
{
	namespace
	{
		double steadySeconds()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// A device paces its blocks at the pace of their audio. A validator or an offline render runs many times faster, a
		// stalled host far slower
		constexpr double g_minPace = 0.5;
		constexpr double g_maxPace = 2.0;
	}

	HostAudioWorkgroup::HostAudioWorkgroup()
		: m_query([] { synthLib::updateHostAudioWorkgroup(); })
	{
#ifdef __APPLE__
		// the host starts and stops its device and the user switches devices in the host's settings, so look again
		// every now and then; the look itself only asks CoreAudio when real-time audio is running, see poll()
		startTimer(1000);
#endif
	}

	HostAudioWorkgroup::~HostAudioWorkgroup()
	{
		stopTimer();
	}

	void HostAudioWorkgroup::onBlock(const uint32_t _frames, const double _samplerate, const bool _nonRealtime) noexcept
	{
		m_samplerate.store(_samplerate, std::memory_order_relaxed);
		if(_nonRealtime)
			m_sawOffline.store(true, std::memory_order_relaxed);
		m_frames.fetch_add(_frames, std::memory_order_relaxed);
	}

	void HostAudioWorkgroup::setHostWorkgroup(void* _workgroup, const double _samplerate, const uint32_t _blocksize)
	{
		m_hostProvided.store(_workgroup != nullptr, std::memory_order_relaxed);
		m_joinedByQuery.store(false, std::memory_order_relaxed);
		dsp56k::AudioWorkgroup::set(_workgroup, static_cast<int>(_samplerate), static_cast<int>(_blocksize));
	}

	void HostAudioWorkgroup::setQueryForTest(std::function<void()> _query)
	{
		m_query = std::move(_query);
	}

	void HostAudioWorkgroup::poll(const double _nowSeconds)
	{
		const auto previous = m_lastPoll;
		m_lastPoll = _nowSeconds;

		const auto frames = m_frames.exchange(0, std::memory_order_relaxed);
		const auto offline = m_sawOffline.exchange(false, std::memory_order_relaxed);
		const auto samplerate = m_samplerate.load(std::memory_order_relaxed);

		// the host gave the workgroup itself: nothing to ask
		if(m_hostProvided.load(std::memory_order_relaxed))
			return;

		const auto elapsed = _nowSeconds - previous;
		bool realtime = false;
		if(previous >= 0.0 && elapsed > 0.0 && samplerate > 0.0 && frames > 0 && !offline)
		{
			const auto pace = static_cast<double>(frames) / samplerate / elapsed;
			realtime = pace >= g_minPace && pace <= g_maxPace;
		}

		if(realtime)
		{
			m_queries.fetch_add(1, std::memory_order_relaxed);
			m_query();
			m_joinedByQuery.store(true, std::memory_order_relaxed);
		}
		else if(m_joinedByQuery.load(std::memory_order_relaxed))
		{
			// no real-time audio any more: the workgroup of a device that stopped is let go, as the question itself does
			// when it finds no running device
			m_joinedByQuery.store(false, std::memory_order_relaxed);
			dsp56k::AudioWorkgroup::set(nullptr, 0, 0);
		}
	}

	void HostAudioWorkgroup::timerCallback()
	{
		poll(steadySeconds());
	}
}
