// pluginLib::MidiPorts for the Pulp lane (see shadow/jucePluginLib/midiports.h), over Pulp's MIDI
// system. Incoming messages reach the processor as Physical events, as the original plug-in lane's
// Processor::handleIncomingMidiMessage builds them: sysex framed with F0/F7, 1-3 byte messages as
// short messages. Outgoing messages are sent from a sender thread, as before.
//
// send() carries short messages only: it runs on the audio thread, so sysex given to it is counted and dropped
// (getDroppedSysexCount). A patch transfer (sendSysexTransfer) sends whole sysex messages through the SDK's
// MidiOutput::send_sysex, which CoreMIDI implements; the Linux and Windows outputs have none, so there the transfer
// is not offered (canSendSysex).

#include "jucePluginLib/midiports.h"

#include "jucePluginLib/processor.h"

#include "baseLib/binarystream.h"
#include "synthLib/midiBufferParser.h"
#include "synthLib/midiTypes.h"

#include <pulp/midi/device.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <atomic>
#include <thread>
#include <vector>

namespace pluginLib
{
	struct MidiPorts::Impl
	{
		std::unique_ptr<pulp::midi::MidiSystem> system = pulp::midi::create_midi_system();

		// Incoming MIDI reaches the processor through a gate the fork owns: the SDK documents no guarantee that
		// MidiInput::close() waits for a running callback, so closing flips alive and then waits for the callbacks in
		// flight to leave before the input goes. A callback that enters after the flip leaves without touching the
		// processor. Never close the input from inside one of its own callbacks: that wait would never end
		struct InputGate
		{
			std::atomic<bool> alive{true};
			std::atomic<int> inFlight{0};
		};
		std::unique_ptr<pulp::midi::MidiInput> input;
		std::shared_ptr<InputGate> inputGate;
		std::string inputId;
		std::function<bool()> inputHookForTest;	// runs inside an input callback, while it counts as in flight; false stops it there

		// guards output and outputId for everyone but the sender thread, which only runs while the port stays as it is
		std::mutex outMutex;
		std::unique_ptr<pulp::midi::MidiOutput> output;
		std::string outputId;
		std::atomic<bool> outputOpen{false};

		// The audio thread, the editor and MIDI learn feedback all send. Producers take producersMutex among themselves
		// only, to write a slot and publish it; the sender thread reads and frees slots with no lock (single consumer),
		// so it can never hold up a producer, and a full ring drops the message. Slots hold short messages only:
		// sysex is counted and dropped in send(), so a send never allocates
		struct ShortEvent { uint8_t a = 0, b = 0, c = 0; };
		std::mutex producersMutex;
		std::array<ShortEvent, SendQueueSize> ring{};
		std::atomic<uint64_t> written{0};	// slots published, advanced by producers
		std::atomic<uint64_t> read{0};		// slots consumed, advanced by the sender only
		std::atomic<uint64_t> wake{0};		// bumped on every publish and on stop; the sender waits on it
		std::atomic<bool> stopSender{false};
		std::thread sender;
		std::atomic<uint64_t> droppedSysex{0};
		std::atomic<uint64_t> droppedQueueFull{0};
		std::function<void()> popHookForTest;	// runs between reading a slot and freeing it

		// A patch transfer: whole sysex messages the sender thread sends one at a time, paced at MIDI wire speed.
		// transferMutex guards the list, its completion and the count sent; transferPending says a list is waiting
		std::mutex transferMutex;
		std::vector<std::vector<uint8_t>> transfer;
		TransferComplete transferComplete;
		size_t transferSent = 0;
		std::atomic<bool> transferPending{false};
	};

	namespace
	{
		// ends the running transfer, if any: completion gets the messages handed to the port and the total
		void finishTransfer(MidiPorts::Impl& impl)
		{
			std::vector<std::vector<uint8_t>> done;
			MidiPorts::TransferComplete complete;
			size_t sent = 0;
			{
				std::lock_guard lock(impl.transferMutex);
				done = std::move(impl.transfer);
				impl.transfer.clear();
				complete = std::move(impl.transferComplete);
				impl.transferComplete = {};
				sent = impl.transferSent;
				impl.transferSent = 0;
				impl.transferPending = false;
			}
			if (complete && !done.empty())
				complete(sent, done.size());
		}

		void closeOutput(MidiPorts::Impl& impl)
		{
			impl.outputOpen = false;
			impl.stopSender = true;
			impl.wake.fetch_add(1);
			impl.wake.notify_one();
			// the sender uses the port without a lock, it has to be gone before the port is
			if (impl.sender.joinable())
				impl.sender.join();
			// a transfer the closed port did not finish, or one that came in while it closed, ends here
			finishTransfer(impl);
			{
				std::lock_guard lock(impl.outMutex);
				impl.output.reset();
				impl.outputId.clear();
			}
			// a send that got past the open check while the port closed must not go out to the next one
			std::lock_guard lock(impl.producersMutex);
			impl.read.store(impl.written.load());
		}

		bool openOutput(MidiPorts::Impl& impl, std::unique_ptr<pulp::midi::MidiOutput> out, const std::string& id)
		{
			pulp::midi::MidiOutput* port = out.get();
			// a transfer that came in while the previous port closed was never sent: it ends here, not on this port
			finishTransfer(impl);
			{
				std::lock_guard lock(impl.outMutex);
				impl.output = std::move(out);
				impl.outputId = id;
			}
			impl.stopSender = false;
			impl.sender = std::thread([&impl, port]
			{
				using Clock = std::chrono::steady_clock;
				auto nextSysex = Clock::now();
				Clock::time_point refusedSince{};
				while (true)
				{
					const auto w = impl.wake.load();
					if (impl.stopSender)
						return;
					const auto r = impl.read.load(std::memory_order_relaxed);
					const bool shortWaiting = r != impl.written.load(std::memory_order_acquire);
					if (impl.transferPending && Clock::now() >= nextSysex)
					{
						std::vector<uint8_t> msg;
						{
							std::lock_guard lock(impl.transferMutex);
							if (impl.transferSent < impl.transfer.size())
								msg = impl.transfer[impl.transferSent];
						}
						const bool valid = pulp::midi::is_valid_sysex_message(msg);
						const auto now = Clock::now();
						if (valid && !port->send_sysex(msg))
						{
							// the backend holds as many messages as it takes: try again shortly, for at most two seconds
							if (refusedSince == Clock::time_point{})
								refusedSince = now;
							if (now - refusedSince < std::chrono::seconds(2))
							{
								nextSysex = now + std::chrono::milliseconds(5);
								continue;
							}
							refusedSince = {};
							finishTransfer(impl);
							continue;
						}
						refusedSince = {};
						if (!valid)
						{
							finishTransfer(impl);	// not one complete sysex message: the rest is not sent either
							continue;
						}
						// MIDI DIN carries 3125 bytes/s; leave a further 20 ms for the receiver to apply the message
						nextSysex = now + std::chrono::microseconds(320LL * static_cast<long long>(msg.size())) + std::chrono::milliseconds(20);
						bool last = false;
						{
							std::lock_guard lock(impl.transferMutex);
							last = ++impl.transferSent >= impl.transfer.size();
						}
						if (last)
							finishTransfer(impl);
						continue;
					}
					if (!shortWaiting)
					{
						if (impl.transferPending)
						{
							// the next transfer message is not due yet: wait for it, or for a short message
							const auto left = nextSysex - Clock::now();
							std::this_thread::sleep_for(std::min<Clock::duration>(left, std::chrono::milliseconds(5)));
						}
						else
							impl.wake.wait(w);	// until a publish, a transfer or a stop changes it
						continue;
					}
					const auto ev = impl.ring[r % impl.ring.size()];
					if (impl.popHookForTest)
						impl.popHookForTest();
					impl.read.store(r + 1, std::memory_order_release);
					// no lock held: a slow port holds up nobody but this thread
					const auto len = synthLib::MidiBufferParser::lengthFromStatusByte(ev.a);
					pulp::midi::MidiEvent e{};
					e.message = len == 1 ? choc::midi::ShortMessage(ev.a, 0, 0)
						: len == 2 ? choc::midi::ShortMessage(ev.a, ev.b, 0)
						: choc::midi::ShortMessage(ev.a, ev.b, ev.c);
					port->send(e);
				}
			});
			impl.outputOpen = true;
			return true;
		}
	}

	MidiPorts::MidiPorts(Processor& _processor) : m_processor(_processor), m_impl(std::make_unique<Impl>())
	{
	}

	MidiPorts::~MidiPorts()
	{
		close();
	}

	std::string MidiPorts::getInputId() const
	{
		return m_impl->input ? m_impl->inputId : std::string();
	}

	std::string MidiPorts::getOutputId() const
	{
		std::lock_guard lock(m_impl->outMutex);
		return m_impl->output ? m_impl->outputId : std::string();
	}

	void MidiPorts::saveChunkData(baseLib::BinaryStream& _binaryStream) const
	{
		baseLib::ChunkWriter cw(_binaryStream, "mpIO", 1);
		_binaryStream.write(getInputId());
		_binaryStream.write(getOutputId());
	}

	void MidiPorts::loadChunkData(baseLib::ChunkReader& _cr)
	{
		_cr.add("mpIO", 1, [&](baseLib::BinaryStream& _data, uint32_t)
		{
			const auto input = _data.readString();
			const auto output = _data.readString();

			setMidiInput(input);
			setMidiOutput(output);
		});
	}

	void MidiPorts::close()
	{
		setMidiInput({});
		setMidiOutput({});
	}

	bool MidiPorts::isMidiOutValid() const
	{
		return m_impl->outputOpen;
	}

	uint64_t MidiPorts::getDroppedQueueFullCount() const
	{
		return m_impl->droppedQueueFull.load();
	}

	uint64_t MidiPorts::getDroppedSysexCount() const
	{
		return m_impl->droppedSysex.load();
	}

	bool MidiPorts::canSendSysex() const
	{
#if defined(__APPLE__)
		return true;	// CoreMIDI: the SDK's MidiOutput::send_sysex
#else
		return false;	// the SDK's Linux and Windows outputs send short messages only
#endif
	}

	bool MidiPorts::sendSysexTransfer(const std::vector<std::vector<uint8_t>>& _messages, TransferComplete _complete)
	{
		auto& impl = *m_impl;
		if (!canSendSysex() || !impl.outputOpen || _messages.empty())
			return false;
		{
			std::lock_guard lock(impl.transferMutex);
			if (!impl.transfer.empty())
				return false;
			impl.transfer = _messages;
			impl.transferComplete = std::move(_complete);
			impl.transferSent = 0;
			impl.transferPending = true;
		}
		impl.wake.fetch_add(1);
		impl.wake.notify_one();
		return true;
	}

	void MidiPorts::send(const synthLib::SMidiEvent& _message)
	{
		auto& impl = *m_impl;
		if (!impl.outputOpen)
			return;
		// Pulp's MIDI output sends short messages only: sysex is counted here and never copied
		if (!_message.sysex.empty())
		{
			++impl.droppedSysex;
			return;
		}
		{
			std::lock_guard lock(impl.producersMutex);
			const auto w = impl.written.load(std::memory_order_relaxed);
			if (w - impl.read.load(std::memory_order_acquire) >= impl.ring.size())
			{
				++impl.droppedQueueFull;
				return;
			}
			impl.ring[w % impl.ring.size()] = {_message.a, _message.b, _message.c};
			impl.written.store(w + 1, std::memory_order_release);
		}
		impl.wake.fetch_add(1);
		impl.wake.notify_one();
	}

	void MidiPorts::setSenderPopHookForTest(std::function<void()> _hook)
	{
		m_impl->popHookForTest = std::move(_hook);
	}

	bool MidiPorts::setMidiOutput(const std::string& _out)
	{
		auto& impl = *m_impl;
		closeOutput(impl);

		if (_out.empty() || !impl.system)
			return false;

		auto out = impl.system->create_output();
		if (!out || !out->open(_out))
			return false;

		return openOutput(impl, std::move(out), _out);
	}

	bool MidiPorts::setMidiOutputForTest(std::unique_ptr<pulp::midi::MidiOutput> _out, const std::string& _id)
	{
		closeOutput(*m_impl);
		return _out && openOutput(*m_impl, std::move(_out), _id);
	}

	namespace
	{
		// The SDK documents no guarantee that MidiInput::close() waits for a running callback, and the fork cannot
		// know when the SDK's own call frame has returned, so closed inputs are kept for the process lifetime, never
		// freed. That costs one input object per close (a user reopening ports) and rules out freeing one under a
		// running callback. It can go once the pinned SDK documents that close() waits for its callbacks.
		void keepForProcessLifetime(std::unique_ptr<pulp::midi::MidiInput> _in)
		{
			static std::mutex s_mutex;
			static auto* s_kept = new std::vector<std::unique_ptr<pulp::midi::MidiInput>>();	// never destroyed
			std::lock_guard lock(s_mutex);
			s_kept->push_back(std::move(_in));
		}

		// held by an input callback while it runs; see Impl::InputGate
		struct InFlight
		{
			MidiPorts::Impl::InputGate& gate;
			explicit InFlight(MidiPorts::Impl::InputGate& _g) : gate(_g) { gate.inFlight.fetch_add(1); }
			~InFlight() { gate.inFlight.fetch_sub(1); }
			bool alive() const { return gate.alive.load(); }
		};
	}

	void MidiPorts::closeInput()
	{
		auto& impl = *m_impl;
		if (!impl.input)
			return;
		impl.inputGate->alive = false;
		impl.input->close();
		// close() is not documented to wait for a running callback: wait here, before the input and the processor go
		while (impl.inputGate->inFlight.load() != 0)
			std::this_thread::yield();
		keepForProcessLifetime(std::move(impl.input));
		impl.inputGate.reset();
		impl.inputId.clear();
	}

	bool MidiPorts::setMidiInputForTest(std::unique_ptr<pulp::midi::MidiInput> _in, const std::string& _id)
	{
		closeInput();
		return _in && openInput(std::move(_in), _id);
	}

	void MidiPorts::setInputHookForTest(std::function<bool()> _hook)
	{
		m_impl->inputHookForTest = std::move(_hook);
	}

	bool MidiPorts::setMidiInput(const std::string& _in)
	{
		auto& impl = *m_impl;
		closeInput();

		if (_in.empty() || !impl.system)
			return false;

		auto in = impl.system->create_input();
		if (!in)
			return false;
		return openInput(std::move(in), _in);
	}

	bool MidiPorts::openInput(std::unique_ptr<pulp::midi::MidiInput> _in, const std::string& _id)
	{
		auto& impl = *m_impl;
		auto gate = std::make_shared<Impl::InputGate>();
		auto& processor = m_processor;
		auto* hook = &impl.inputHookForTest;
		_in->set_sysex_callback([gate, &processor, hook](const std::vector<uint8_t>& _bytes, double)
		{
			const InFlight f(*gate);
			if (!f.alive())
				return;
			if (*hook && !(*hook)())
				return;
			synthLib::SMidiEvent sm(synthLib::MidiEventSource::Physical);
			sm.sysex.reserve(_bytes.size() + 2);
			if (_bytes.empty() || _bytes.front() != 0xf0)
				sm.sysex.push_back(0xf0);
			sm.sysex.insert(sm.sysex.end(), _bytes.begin(), _bytes.end());
			if (sm.sysex.back() != 0xf7)
				sm.sysex.push_back(0xf7);
			processor.addMidiEvent(sm);
		});

		const bool ok = _in->open(_id, [gate, &processor, hook](const pulp::midi::MidiEvent& _e)
		{
			const InFlight f(*gate);
			if (!f.alive())
				return;
			if (*hook && !(*hook)())
				return;
			synthLib::SMidiEvent sm(synthLib::MidiEventSource::Physical);
			const auto count = _e.size();
			if (count >= 1 && count <= 3)
				synthLib::setShortMessage(sm, _e.data(), count);
			else
				sm.sysex.assign(_e.data(), _e.data() + count);
			processor.addMidiEvent(sm);
		});
		if (!ok)
			return false;

		impl.input = std::move(_in);
		impl.inputGate = std::move(gate);
		impl.inputId = _id;
		return true;
	}
}
