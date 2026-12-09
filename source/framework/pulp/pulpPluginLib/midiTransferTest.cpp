// pluginLib::MidiPorts::sendSysexTransfer, the patch manager's "Send to MIDI Output": the order and pacing of the
// messages, short messages going out between them, the ways a transfer ends early, and, on macOS, a transfer that
// reaches a CoreMIDI destination this test creates (a virtual one, in this process).

#include "jucePluginLib/dummydevice.h"
#include "jucePluginLib/midiports.h"
#include "jucePluginLib/processor.h"

#include <pulp/midi/device.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#if defined(__APPLE__)
#include <CoreMIDI/CoreMIDI.h>
#endif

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
			Properties{"PulpMidiTransferTest", "The Usual Suspects", true, true, false, false, "PuMt", "", {}})
		{
		}
		synthLib::Device* newDevice(const synthLib::DeviceCreateParams&) override { return new pluginLib::DummyDevice({}); }
		pluginLib::Controller* createController() override { return nullptr; }
	};

	using Clock = std::chrono::steady_clock;

	// an output that records what it is given, with the time; refuseSysex makes send_sysex refuse every message, as a
	// backend whose queue stays full does
	class RecordingOutput final : public pulp::midi::MidiOutput
	{
	public:
		struct Sent { bool sysex; std::vector<uint8_t> bytes; Clock::time_point at; };

		bool open(const std::string&) override { return true; }
		void close() override {}
		bool is_open() const override { return true; }
		void send(const pulp::midi::MidiEvent& _e) override
		{
			std::lock_guard lock(m_mutex);
			m_sent.push_back({false, std::vector<uint8_t>(_e.data(), _e.data() + _e.size()), Clock::now()});
		}
		bool send_sysex(std::span<const std::uint8_t> _bytes) override
		{
			if (refuseSysex)
				return false;
			std::lock_guard lock(m_mutex);
			m_sent.push_back({true, std::vector<uint8_t>(_bytes.begin(), _bytes.end()), Clock::now()});
			return true;
		}
		std::vector<Sent> sent() { std::lock_guard lock(m_mutex); return m_sent; }
		std::vector<Sent> sentSysex()
		{
			std::vector<Sent> r;
			for (auto& s : sent())
				if (s.sysex)
					r.push_back(s);
			return r;
		}
		std::atomic<bool> refuseSysex{false};
	private:
		std::mutex m_mutex;
		std::vector<Sent> m_sent;
	};

	// completion as the test sees it: the counts, once
	struct Completion
	{
		std::mutex m;
		std::condition_variable cv;
		int calls = 0;
		size_t sent = 0, total = 0;
		pluginLib::MidiPorts::TransferComplete fn()
		{
			return [this](const size_t _sent, const size_t _total)
			{
				std::lock_guard lock(m);
				++calls; sent = _sent; total = _total;
				cv.notify_all();
			};
		}
		bool wait(const int _ms)
		{
			std::unique_lock lock(m);
			return cv.wait_for(lock, std::chrono::milliseconds(_ms), [this] { return calls > 0; });
		}
	};

	std::vector<uint8_t> sysex(const size_t _size, const uint8_t _fill)
	{
		std::vector<uint8_t> m(_size, _fill);
		m.front() = 0xf0;
		m.back() = 0xf7;
		return m;
	}

	synthLib::SMidiEvent noteOn(const uint8_t _note)
	{
		synthLib::SMidiEvent e(synthLib::MidiEventSource::Editor);
		e.a = 0x90; e.b = _note; e.c = 100;
		return e;
	}

	double ms(const Clock::duration _d) { return std::chrono::duration<double, std::milli>(_d).count(); }

#if defined(__APPLE__)
	void testOrderAndPacing(pluginLib::MidiPorts& _ports)
	{
		auto owned = std::make_unique<RecordingOutput>();
		auto* out = owned.get();
		check(_ports.setMidiOutputForTest(std::move(owned), "test-transfer"), "transfer: the test output opens");
		const std::vector<std::vector<uint8_t>> msgs{sysex(10, 0x01), sysex(100, 0x02), sysex(10, 0x03)};
		Completion done;
		check(_ports.sendSysexTransfer(msgs, done.fn()), "transfer: accepted with the output open");
		check(!_ports.sendSysexTransfer(msgs, {}), "transfer: a second one is refused while the first runs");
		_ports.send(noteOn(60));	// a short message while the transfer runs
		check(done.wait(5000) && done.calls == 1 && done.sent == 3 && done.total == 3,
			"transfer: completion once, 3 of 3 sent (" + std::to_string(done.sent) + " of " + std::to_string(done.total) + ")");
		const auto sx = out->sentSysex();
		check(sx.size() == 3 && sx[0].bytes == msgs[0] && sx[1].bytes == msgs[1] && sx[2].bytes == msgs[2],
			"transfer: the port got the three messages, in order and byte for byte");
		if (sx.size() == 3)
		{
			// 320 us a byte (MIDI wire speed) and 20 ms for the receiver, after each message
			const double gap1 = ms(sx[1].at - sx[0].at), gap2 = ms(sx[2].at - sx[1].at);
			check(gap1 >= 23.0 && gap2 >= 52.0, "transfer: paced after each message by its length (" + std::to_string(gap1) + " ms >= 23.2, " +
				std::to_string(gap2) + " ms >= 52)");
		}
		bool shortBetween = false;
		{
			const auto all = out->sent();
			for (size_t i = 0; i < all.size(); ++i)
				if (!all[i].sysex && i > 0 && i + 1 < all.size())
					shortBetween = true;
		}
		check(shortBetween, "transfer: a short message sent meanwhile went out between the transfer's messages");
		check(_ports.sendSysexTransfer({sysex(4, 0x04)}, {}), "transfer: a new one is accepted once the first is done");
		_ports.close();
	}

	void testEarlyEnds(pluginLib::MidiPorts& _ports)
	{
		// a message that is not one complete sysex message ends the transfer there
		{
			auto owned = std::make_unique<RecordingOutput>();
			auto* out = owned.get();
			_ports.setMidiOutputForTest(std::move(owned), "test-invalid");
			Completion done;
			check(_ports.sendSysexTransfer({sysex(6, 0x01), {0xf0, 0x90, 0x01, 0xf7}, sysex(6, 0x03)}, done.fn()), "invalid: accepted");
			check(done.wait(5000) && done.sent == 1 && done.total == 3 && out->sentSysex().size() == 1,
				"invalid: a status byte inside the second message ends the transfer after 1 of 3, and nothing after it is sent");
			_ports.close();
		}
		// a port that refuses every message: the transfer gives up after two seconds rather than waiting for ever
		{
			auto owned = std::make_unique<RecordingOutput>();
			owned->refuseSysex = true;
			_ports.setMidiOutputForTest(std::move(owned), "test-refuse");
			Completion done;
			const auto t0 = Clock::now();
			check(_ports.sendSysexTransfer({sysex(6, 0x01), sysex(6, 0x02)}, done.fn()), "refused: accepted");
			const bool ended = done.wait(6000);
			const double took = ms(Clock::now() - t0);
			check(ended && done.sent == 0 && done.total == 2 && took >= 1900.0, "refused: ends with 0 of 2 after retrying (" + std::to_string(took) + " ms)");
			_ports.close();
		}
		// closing the output mid-transfer ends it with what was sent
		{
			auto owned = std::make_unique<RecordingOutput>();
			auto* out = owned.get();
			_ports.setMidiOutputForTest(std::move(owned), "test-close");
			Completion done;
			// 1000 bytes: 340 ms before the second message is due
			check(_ports.sendSysexTransfer({sysex(1000, 0x01), sysex(1000, 0x02), sysex(1000, 0x03)}, done.fn()), "close: accepted");
			for (int i = 0; i < 200 && out->sentSysex().empty(); ++i)
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			_ports.close();
			check(done.calls == 1 && done.sent == 1 && done.total == 3, "close: the transfer ends at close with 1 of 3 sent (" +
				std::to_string(done.sent) + " of " + std::to_string(done.total) + ")");
		}
		// no output: refused, and no completion
		{
			Completion done;
			check(!_ports.sendSysexTransfer({sysex(6, 0x01)}, done.fn()) && !done.wait(50), "closed: refused with no output, no completion");
		}
	}

	// a real CoreMIDI destination, virtual, created here: the transfer goes through the SDK's CoreMIDI output to it
	void testVirtualDestination(pluginLib::MidiPorts& _ports)
	{
		static std::mutex s_mutex;
		static std::vector<uint8_t> s_received;
		MIDIClientRef client = 0;
		MIDIEndpointRef dest = 0;
		const auto name = "Pulp Transfer Test " + std::to_string(::getpid());
		CFStringRef cfName = CFStringCreateWithCString(nullptr, name.c_str(), kCFStringEncodingUTF8);
		check(MIDIClientCreate(CFSTR("pulpMidiTransferTest"), nullptr, nullptr, &client) == noErr, "virtual: the CoreMIDI client opens");
		check(MIDIDestinationCreateWithBlock(client, cfName, &dest, ^(const MIDIPacketList* _list, void*)
		{
			std::lock_guard lock(s_mutex);
			const MIDIPacket* p = &_list->packet[0];
			for (UInt32 i = 0; i < _list->numPackets; ++i)
			{
				s_received.insert(s_received.end(), p->data, p->data + p->length);
				p = MIDIPacketNext(p);
			}
		}) == noErr, "virtual: the destination is created");
		CFRelease(cfName);

		std::string id;
		for (int i = 0; i < 100 && id.empty(); ++i)
		{
			for (const auto& o : pulp::midi::create_midi_system()->enumerate_outputs())
				if (o.name.find(name) != std::string::npos)
					id = o.id;
			if (id.empty())
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		check(!id.empty(), "virtual: the destination is listed as a MIDI output (" + id + ")");
		check(!id.empty() && _ports.setMidiOutput(id) && _ports.isMidiOutValid(), "virtual: it opens as the plug-in's MIDI output");

		const std::vector<std::vector<uint8_t>> msgs{sysex(300, 0x11), sysex(24, 0x22)};
		std::vector<uint8_t> expected;
		for (const auto& m : msgs)
			expected.insert(expected.end(), m.begin(), m.end());
		Completion done;
		check(_ports.sendSysexTransfer(msgs, done.fn()), "virtual: the transfer is accepted");
		check(done.wait(10000) && done.sent == 2 && done.total == 2, "virtual: completion with 2 of 2 handed to CoreMIDI");
		// delivery is at wire speed and asynchronous: wait for the bytes
		std::vector<uint8_t> got;
		for (int i = 0; i < 500; ++i)
		{
			{
				std::lock_guard lock(s_mutex);
				got = s_received;
			}
			if (got.size() >= expected.size())
				break;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		check(got == expected, "virtual: the destination received both messages byte for byte (" + std::to_string(got.size()) + " of " +
			std::to_string(expected.size()) + " bytes)");
		_ports.close();
		MIDIEndpointDispose(dest);
		MIDIClientDispose(client);
	}
#endif
}

int main()
{
	const auto root = std::filesystem::temp_directory_path() / ("pulp-midi-transfer-test-" + std::to_string(::getpid()));
	std::filesystem::create_directories(root);
	setenv("TUS_DATA_FOLDER", (root.string() + "/").c_str(), 1);
	{
		TestProcessor p;
		auto& ports = p.getMidiPorts();
#if defined(__APPLE__)
		check(ports.canSendSysex(), "macOS: the MIDI output can carry a patch transfer");
		testOrderAndPacing(ports);
		testEarlyEnds(ports);
		testVirtualDestination(ports);
#else
		check(!ports.canSendSysex(), "this platform's MIDI output sends short messages only: no patch transfer");
		check(ports.setMidiOutputForTest(std::make_unique<RecordingOutput>(), "test"), "the test output opens");
		check(!ports.sendSysexTransfer({sysex(6, 0x01)}, {}), "a transfer is refused with the output open");
		ports.close();
#endif
	}
	std::filesystem::remove_all(root);
	std::printf("%s: %d failure(s)\n", g_failures ? "FAIL" : "PASS", g_failures);
	return g_failures;
}
