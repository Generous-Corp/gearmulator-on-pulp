// When the plug-in asks CoreAudio for the host's audio workgroup, and how the emulation threads follow a workgroup the host
// publishes itself. Headless: the question is counted through a stand-in, the clock is the test's own, no device is opened.
//  1. a plug-in that is loaded and never processes asks nothing, however long it lives (a test host, a scanner);
//  2. blocks that arrive faster than their audio (a validator, an offline render) ask nothing; control: the same count of
//     blocks at the pace of a device asks;
//  3. blocks the host marks as offline ask nothing;
//  4. real-time blocks ask once per look, and stop asking when they stop;
//  5. a workgroup the host published ends the questions, and asking resumes when it takes the workgroup back;
//  6. (macOS) a thread that follows the emulation threads' protocol joins the published workgroup, and does not when none
//     was published.

#include "jucePluginLib/hostAudioWorkgroup.h"

#include "dsp56kBase/audioworkgroup.h"

#include <cstdio>
#include <thread>

#ifdef __APPLE__
#	include <cerrno>
#	include <os/workgroup.h>

#endif

namespace
{
	int g_failures = 0;
	void check(const bool _ok, const char* _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what);
		if(!_ok)
			++g_failures;
	}

	// a workgroup to publish: a real one on macOS (the emulation threads retain it), a token elsewhere, where it is never touched
	void* makeWorkgroup()
	{
#ifdef __APPLE__
		if(__builtin_available(macOS 11.0, *))
			return os_workgroup_parallel_create("gm host workgroup test", nullptr);
		return nullptr;
#else
		static int token;
		return &token;
#endif
	}
	void releaseWorkgroup(void* _wg)
	{
#ifdef __APPLE__
		if(_wg)
			os_release(_wg);
#else
		(void)_wg;
#endif
	}

	constexpr double g_rate = 48000.0;
	constexpr uint32_t g_block = 512;

	// _blocks blocks that hold _seconds of audio between them, so a look _seconds later finds that pace
	void feed(pluginLib::HostAudioWorkgroup& _hw, const double _audioSeconds, const bool _offline = false)
	{
		const auto blocks = static_cast<uint32_t>(_audioSeconds * g_rate / g_block);
		for(uint32_t i = 0; i < blocks; ++i)
			_hw.onBlock(g_block, g_rate, _offline);
	}

	struct Counted
	{
		pluginLib::HostAudioWorkgroup hw;
		Counted() { hw.setQueryForTest([] {}); }
	};
}

int main()
{
	{
		Counted c;
		double t = 100.0;
		for(int i = 0; i < 60; ++i)
			c.hw.poll(t += 1.0);
		check(c.hw.getQueryCount() == 0, "loaded and never processing: CoreAudio is not asked in a minute");
	}
	{
		Counted c;
		double t = 100.0;
		c.hw.poll(t);
		for(int i = 0; i < 10; ++i)
		{
			feed(c.hw, 10.0);	// ten seconds of audio in a second: ten times faster than real time
			c.hw.poll(t += 1.0);
		}
		check(c.hw.getQueryCount() == 0, "blocks ten times faster than their audio (a validator): CoreAudio is not asked");

		Counted d;
		t = 100.0;
		d.hw.poll(t);
		for(int i = 0; i < 10; ++i)
		{
			feed(d.hw, 1.0);	// a second of audio in a second
			d.hw.poll(t += 1.0);
		}
		check(d.hw.getQueryCount() == 10, "control: blocks at the pace of a device: CoreAudio is asked at each look");
	}
	{
		Counted c;
		double t = 100.0;
		c.hw.poll(t);
		for(int i = 0; i < 5; ++i)
		{
			feed(c.hw, 1.0, true);
			c.hw.poll(t += 1.0);
		}
		check(c.hw.getQueryCount() == 0, "blocks the host marks as offline, at any pace: CoreAudio is not asked");
	}
	{
		Counted c;
		double t = 100.0;
		c.hw.poll(t);
		feed(c.hw, 1.0);
		c.hw.poll(t += 1.0);
		feed(c.hw, 1.0);
		c.hw.poll(t += 1.0);
		check(c.hw.getQueryCount() == 2, "real-time blocks: asked at each look");
		c.hw.poll(t += 1.0);	// the host stopped its device
		c.hw.poll(t += 1.0);
		check(c.hw.getQueryCount() == 2, "and not once they stop");
		feed(c.hw, 1.0);
		c.hw.poll(t += 1.0);
		check(c.hw.getQueryCount() == 3, "and again when they resume");
	}
	{
		Counted c;
		double t = 100.0;
		c.hw.poll(t);
		void* wg = makeWorkgroup();
		c.hw.setHostWorkgroup(wg, g_rate, g_block);
		for(int i = 0; i < 5; ++i)
		{
			feed(c.hw, 1.0);
			c.hw.poll(t += 1.0);
		}
		check(c.hw.getQueryCount() == 0, "the host published its workgroup: CoreAudio is not asked");
		c.hw.setHostWorkgroup(nullptr, g_rate, g_block);
		feed(c.hw, 1.0);
		c.hw.poll(t += 1.0);
		check(c.hw.getQueryCount() == 1, "the host took it back: asking resumes while real-time audio runs");
		releaseWorkgroup(wg);
	}
#ifdef __APPLE__
	if(__builtin_available(macOS 11.0, *))
	{
		const auto joinsAgain = [](os_workgroup_t _wg, const bool _update)
		{
			bool already = false;
			std::thread t([&]
			{
				dsp56k::AudioWorkgroup::Member member(true);
				if(_update)
					member.update();
				os_workgroup_join_token_s token;
				const int r = os_workgroup_join(_wg, &token);
				already = r == EALREADY;
				if(r == 0)
					os_workgroup_leave(_wg, &token);
			});
			t.join();
			return already;
		};

		os_workgroup_t wg = os_workgroup_parallel_create("gm host workgroup test", nullptr);
		check(wg != nullptr, "a workgroup to publish exists");
		if(wg)
		{
			pluginLib::HostAudioWorkgroup hw;
			hw.setQueryForTest([] {});
			check(!joinsAgain(wg, true), "control: no workgroup published: an emulation thread is not a member of it");
			hw.setHostWorkgroup(wg, g_rate, g_block);
			check(joinsAgain(wg, true), "the host's workgroup published: an emulation thread that follows the protocol is a member");
			hw.setHostWorkgroup(nullptr, g_rate, g_block);
			check(!joinsAgain(wg, true), "taken back: a thread that follows the protocol is not a member");
			os_release(wg);
		}
	}
#endif

	std::printf("%s (%d failures)\n", g_failures ? "FAILED" : "PASSED", g_failures);
	return g_failures ? 1 : 0;
}
