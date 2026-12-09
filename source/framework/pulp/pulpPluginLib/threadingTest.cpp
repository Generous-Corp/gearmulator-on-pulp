// The plug-in layer against its own threads, as upstream made it (Pulp lane counterparts):
//
// parameter   the last-change bookkeeping a parameter keeps (value, origin, send time) is atomic: host automation and
//             MIDI learn change it on the audio or a MIDI thread, the editor and synth dumps on the main thread
// midi-out    send() never waits for a port that is busy sending, nor for the sender thread while it takes a
//             message off the queue, and a full send queue drops the message rather than grow; sysex is counted and
//             dropped in send() itself, so the audio thread never copies it
// midi-in     closing the input waits for an input callback that is running (the SDK does not document that
//             MidiInput::close() does),
//             and a callback that arrives after the close leaves without reaching the processor
// teardown    destroying a processor waits for a MIDI input call under way (Processor::shutdown())
//
// Each case prints ok/FAIL lines; the exit code is the number of failures.

#include "jucePluginLib/dummydevice.h"
#include "jucePluginLib/midiports.h"
#include "jucePluginLib/parameter.h"
#include "jucePluginLib/processor.h"

#include <pulp/midi/device.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>

#include <unistd.h>

namespace pluginLib
{
	struct ParameterThreadingTest
	{
		static constexpr bool lastValueAtomic = std::is_same_v<decltype(Parameter::m_lastValue), std::atomic<int64_t>>;
		static constexpr bool originAtomic = std::is_same_v<decltype(Parameter::m_lastValueOrigin), std::atomic<Parameter::Origin>>;
		static constexpr bool sendTimeAtomic = std::is_same_v<decltype(Parameter::m_lastSendTime), std::atomic<uint64_t>>;
	};

	struct ProcessorThreadingTest
	{
		static void enterMidiInput(Processor& _p) { _p.m_midiInputCalls.fetch_add(1); }
		static void leaveMidiInput(Processor& _p) { _p.m_midiInputCalls.fetch_sub(1); }
		static constexpr bool latencyAtomic = std::is_same_v<decltype(Processor::m_reportedLatency), std::atomic<uint32_t>>;
	};
}

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	class TestProcessor final : public pluginLib::Processor
	{
	public:
		TestProcessor() : Processor(BusesProperties().withOutput("Out", pluginLib::stereoBus(), true),
			Properties{"PulpThreadingTest", "The Usual Suspects", true, true, false, false, "PuTh", "", {}})
		{
		}
		synthLib::Device* newDevice(const synthLib::DeviceCreateParams&) override { return new pluginLib::DummyDevice({}); }
		pluginLib::Controller* createController() override { return nullptr; }
	};

	// an output whose send() blocks until released, as a port busy with a long message does
	class StalledOutput final : public pulp::midi::MidiOutput
	{
	public:
		bool open(const std::string&) override { return true; }
		void close() override {}
		bool is_open() const override { return true; }
		void send(const pulp::midi::MidiEvent&) override
		{
			std::unique_lock lock(m_mutex);
			++m_inSend;
			m_cv.notify_all();
			m_cv.wait(lock, [this] { return m_released; });
			++m_sent;
		}
		void release() { std::lock_guard lock(m_mutex); m_released = true; m_cv.notify_all(); }
		bool waitInSend(const int _ms)
		{
			std::unique_lock lock(m_mutex);
			return m_cv.wait_for(lock, std::chrono::milliseconds(_ms), [this] { return m_inSend > 0; });
		}
		std::mutex m_mutex;
		std::condition_variable m_cv;
		bool m_released = false;
		int m_inSend = 0;
		int m_sent = 0;
	};

	// an input the test drives: it keeps its callback after close(), as a CoreMIDI read block that is already running
	// does, so a late delivery can be made on purpose
	class FakeInput final : public pulp::midi::MidiInput
	{
	public:
		bool open(const std::string&, pulp::midi::MidiInputCallback _cb) override { m_cb = std::move(_cb); m_open = true; return true; }
		void close() override { m_open = false; }
		bool is_open() const override { return m_open; }
		void deliver(const uint8_t _status, const uint8_t _d1, const uint8_t _d2)
		{
			pulp::midi::MidiEvent e{};
			e.message = choc::midi::ShortMessage(_status, _d1, _d2);
			if (m_cb)
				m_cb(e);
			// the rest of the delivering frame, as the SDK's read block has one after our callback returns: it uses
			// the input object, so that object must still exist
			if (m_frameReturnMs)
				std::this_thread::sleep_for(std::chrono::milliseconds(m_frameReturnMs));
			m_delivered.fetch_add(1);
		}
		pulp::midi::MidiInputCallback m_cb;
		std::atomic<bool> m_open{false};
		std::atomic<int> m_delivered{0};
		int m_frameReturnMs = 0;
	};

	synthLib::SMidiEvent noteOn(const uint8_t _note)
	{
		synthLib::SMidiEvent e(synthLib::MidiEventSource::Editor);
		e.a = 0x90; e.b = _note; e.c = 100;
		return e;
	}

	void testParameter()
	{
		check(pluginLib::ParameterThreadingTest::lastValueAtomic, "parameter: the last value is std::atomic<int64_t> (NoValue sentinel)");
		check(pluginLib::ParameterThreadingTest::originAtomic, "parameter: the last value's origin is atomic");
		check(pluginLib::ParameterThreadingTest::sendTimeAtomic, "parameter: the last send time is atomic");
		check(pluginLib::ProcessorThreadingTest::latencyAtomic, "processor: the reported latency is std::atomic<uint32_t>");
	}

	void testMidiOut(pluginLib::Processor& _p)
	{
		auto& ports = _p.getMidiPorts();
		auto stalledOwned = std::make_unique<StalledOutput>();
		auto* stalled = stalledOwned.get();
		check(ports.setMidiOutputForTest(std::move(stalledOwned), "test-stalled"), "midi-out: the test output opens");

		ports.send(noteOn(60));
		check(stalled->waitInSend(2000), "midi-out: the sender thread is inside the port's send (stalled)");

		// 1 in the port, the queue's worth accepted, the rest dropped; on another thread with a deadline, so a
		// blocking send() shows up as a timeout instead of hanging the test
		constexpr int extra = 200;
		auto result = std::async(std::launch::async, [&]
		{
			const auto t0 = std::chrono::steady_clock::now();
			for (int i = 0; i < extra; ++i)
				ports.send(noteOn(static_cast<uint8_t>(i & 0x7f)));
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		});
		const bool returned = result.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
		check(returned, "midi-out: 200 sends return while the port is stalled (none waits for it)");
		if (returned)
			std::printf("     200 sends took %.3f ms\n", result.get());
		const auto dropped = ports.getDroppedQueueFullCount();
		std::printf("     dropped %llu (expected %d)\n", static_cast<unsigned long long>(dropped), extra - static_cast<int>(pluginLib::MidiPorts::SendQueueSize));
		check(dropped == static_cast<uint64_t>(extra) - pluginLib::MidiPorts::SendQueueSize, "midi-out: a full queue drops exactly what does not fit; it does not grow");

		stalled->release();
		ports.close();
		check(!ports.isMidiOutValid(), "midi-out: closed");
		if (!returned)
			result.wait();	// the stalled port is released now, a blocked send() can finish before the processor goes
	}

	// the sender held between reading a message and freeing its slot: a producer must not wait for it
	void testMidiOutPop(pluginLib::Processor& _p)
	{
		auto& ports = _p.getMidiPorts();
		std::mutex m; std::condition_variable cv; bool inPop = false, release = false;
		ports.setSenderPopHookForTest([&]
		{
			std::unique_lock lock(m);
			inPop = true; cv.notify_all();
			cv.wait(lock, [&] { return release; });
		});
		auto out = std::make_unique<StalledOutput>();
		out->release();	// the port itself sends at once
		check(ports.setMidiOutputForTest(std::move(out), "test-pop"), "midi-out pop: the test output opens");
		ports.send(noteOn(61));
		bool held;
		{
			std::unique_lock lock(m);
			held = cv.wait_for(lock, std::chrono::seconds(2), [&] { return inPop; });
		}
		check(held, "midi-out pop: the sender thread is held inside its pop");

		auto result = std::async(std::launch::async, [&]
		{
			for (int i = 0; i < 50; ++i)
				ports.send(noteOn(static_cast<uint8_t>(i)));
			return true;
		});
		const bool returned = result.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
		check(returned, "midi-out pop: 50 sends return while the sender is held mid-pop (no producer waits for it)");

		{
			std::lock_guard lock(m);
			release = true;
		}
		cv.notify_all();
		if (!returned)
			result.wait();
		ports.close();
		ports.setSenderPopHookForTest({});
	}

	// sysex is dropped and counted by send() itself, before anything is queued: the count moves at once, even while the
	// sender is stalled and could not have seen it
	void testMidiOutSysex(pluginLib::Processor& _p)
	{
		auto& ports = _p.getMidiPorts();
		auto stalledOwned = std::make_unique<StalledOutput>();
		auto* stalled = stalledOwned.get();
		check(ports.setMidiOutputForTest(std::move(stalledOwned), "test-sysex"), "midi-out sysex: the test output opens");
		ports.send(noteOn(62));
		check(stalled->waitInSend(2000), "midi-out sysex: the sender is stalled in the port");
		const auto before = ports.getDroppedSysexCount();
		synthLib::SMidiEvent sx(synthLib::MidiEventSource::Editor);
		sx.sysex = {0xf0, 0x7d, 0x01, 0xf7};
		ports.send(sx);
		check(ports.getDroppedSysexCount() == before + 1, "midi-out sysex: send() itself counts and drops the sysex");
		stalled->release();
		ports.close();
	}

	void testMidiInClose(pluginLib::Processor& _p)
	{
		auto& ports = _p.getMidiPorts();
		std::mutex m; std::condition_variable cv; bool entered = false, release = false; std::atomic<int> calls{0};
		ports.setInputHookForTest([&]
		{
			++calls;
			std::unique_lock lock(m);
			entered = true; cv.notify_all();
			cv.wait(lock, [&] { return release; });
			return false;	// the test processor has no controller: the callback stops here, inside the gate
		});
		auto owned = std::make_unique<FakeInput>();
		auto* fake = owned.get();
		check(ports.setMidiInputForTest(std::move(owned), "test-in"), "midi-in: the test input opens");
		// keep a copy of the callback: the input object goes with the close
		auto lateCallback = fake->m_cb;

		std::thread delivery([&] { fake->deliver(0x90, 64, 100); });
		bool held;
		{
			std::unique_lock lock(m);
			held = cv.wait_for(lock, std::chrono::seconds(2), [&] { return entered; });
		}
		check(held, "midi-in: an input callback is running (held inside)");

		std::atomic<bool> closed{false};
		std::thread closer([&] { ports.setMidiInput({}); closed = true; });
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		const bool waited = !closed;
		check(waited, "midi-in: closing the input waits while a callback is running");
		{
			std::lock_guard lock(m);
			release = true;
		}
		cv.notify_all();
		delivery.join();
		closer.join();
		check(closed, "midi-in: the close completes once the callback has returned");

		// a delivery after the close: the callback leaves without reaching the hook or the processor
		const int before = calls.load();
		pulp::midi::MidiEvent e{};
		e.message = choc::midi::ShortMessage(0x90, 65, 100);
		lateCallback(e);
		check(calls.load() == before, "midi-in: a callback after the close does not reach the processor");
		ports.setInputHookForTest({});
	}

	// a callback that has left the gate but is still returning through the input's frame while the input is closed
	// and the ports are destroyed: the input object must still be there (under ASan, freeing it is reported)
	void testMidiInFrameReturn()
	{
		auto p = std::make_unique<TestProcessor>();
		auto& ports = p->getMidiPorts();
		ports.setInputHookForTest([] { return false; });
		auto owned = std::make_unique<FakeInput>();
		auto* fake = owned.get();
		fake->m_frameReturnMs = 300;
		check(ports.setMidiInputForTest(std::move(owned), "test-frame"), "midi-in frame: the test input opens");
		std::thread delivery([&] { fake->deliver(0x90, 66, 100); });
		std::this_thread::sleep_for(std::chrono::milliseconds(100));	// the callback has returned, the frame has not
		ports.setMidiInput({});	// close: the input object leaves the ports
		p.reset();				// and the ports and the processor go
		delivery.join();		// the frame finishes, using the input object
		check(fake->m_delivered.load() == 1, "midi-in frame: the delivering frame finished on a live input object");
	}

	void testTeardown()
	{
		auto* p = new TestProcessor();
		pluginLib::ProcessorThreadingTest::enterMidiInput(*p);	// a MIDI input call under way

		// the object stays valid while its destructor waits, so the call can be ended from here
		std::atomic<bool> destroyed{false};
		std::thread t([&] { delete p; destroyed = true; });

		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		const bool waited = !destroyed;
		check(waited, "teardown: destroying the processor waits while a MIDI input call is under way");
		if (waited)
		{
			// the call returns; the teardown goes on
			pluginLib::ProcessorThreadingTest::leaveMidiInput(*p);
			for (int i = 0; i < 300 && !destroyed; ++i)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			check(destroyed, "teardown: it completes once the call has returned");
		}
		t.join();
	}
}

int main()
{
	const auto root = std::filesystem::temp_directory_path() / ("pulp-threading-test-" + std::to_string(::getpid()));
	std::filesystem::create_directories(root);
	setenv("TUS_DATA_FOLDER", (root.string() + "/").c_str(), 1);

	testParameter();
	{
		TestProcessor p;
		testMidiOut(p);
		testMidiOutPop(p);
		testMidiOutSysex(p);
		testMidiInClose(p);
	}
	testMidiInFrameReturn();
	testTeardown();

	std::filesystem::remove_all(root);
	std::printf("%s: %d failure(s)\n", g_failures ? "FAIL" : "PASS", g_failures);
	return g_failures;
}
