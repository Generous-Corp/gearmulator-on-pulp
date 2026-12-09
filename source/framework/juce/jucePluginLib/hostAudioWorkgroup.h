#pragma once

#include "mainThread.h"

#include <atomic>
#include <cstdint>
#include <functional>

namespace pluginLib
{
	// macOS: hands the IO workgroup of the host's audio device to the emulation threads, see
	// synthLib::updateHostAudioWorkgroup. Does nothing elsewhere.
	//
	// Asking CoreAudio for that device makes coreaudiod check the Microphone permission of the process, on recent macOS
	// even for a host that never uses an input (a test host that merely loads the plug-in). So CoreAudio is asked only while
	// the host demonstrably runs a real-time audio device through this plug-in: blocks arrive at the pace of their audio
	// (a validator or an offline render runs faster and never asks), and not once the host has published its workgroup
	// itself (an AU host's render context, setHostWorkgroup), which needs no question at all.
	class HostAudioWorkgroup : MainThreadTimer
	{
	public:
		HostAudioWorkgroup();
		~HostAudioWorkgroup() override;

		// Audio thread, once per block: how many frames the block holds, at which rate, and whether the host renders
		// offline. Lock free
		void onBlock(uint32_t _frames, double _samplerate, bool _nonRealtime) noexcept;

		// The host handed over its render workgroup (nullptr: it took it back). Joined emulation threads follow it, and
		// CoreAudio is not asked while there is one. Any thread, a render thread included: it runs only when the host's
		// context changes (a device starts or stops)
		void setHostWorkgroup(void* _workgroup, double _samplerate, uint32_t _blocksize);

		// One look at the host, what the timer does once per second. _nowSeconds is any steady clock
		void poll(double _nowSeconds);

		// How many times CoreAudio was asked, and a replacement for that question (tests)
		uint64_t getQueryCount() const { return m_queries.load(std::memory_order_relaxed); }
		void setQueryForTest(std::function<void()> _query);

	private:
		void timerCallback() override;

		std::atomic<uint64_t> m_frames{0};			// since the last poll
		std::atomic<double> m_samplerate{0.0};
		std::atomic<bool> m_sawOffline{false};		// since the last poll
		std::atomic<bool> m_hostProvided{false};
		std::atomic<uint64_t> m_queries{0};
		double m_lastPoll = -1.0;
		std::atomic<bool> m_joinedByQuery{false};	// CoreAudio gave a workgroup that is still set
		std::function<void()> m_query;
	};
}
