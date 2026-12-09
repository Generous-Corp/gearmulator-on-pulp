#pragma once

// Pulp-lane shadow of jucePluginLib/midiports.h: the plug-in's own hardware MIDI ports, over
// Pulp's MIDI system instead of the original framework's. Port identifiers are strings as before (CoreMIDI's
// unique id in decimal on macOS); the chunk saved with the plug-in state is the same.
// The counterpart is pulpPluginLib/midiportsPulp.cpp.

#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace synthLib
{
	struct SMidiEvent;
}

namespace baseLib
{
	class ChunkReader;
	class BinaryStream;
}

namespace pulp::midi
{
	class MidiOutput;
	class MidiInput;
}

namespace pluginLib
{
	class Processor;

	class MidiPorts
	{
	public:
		MidiPorts(Processor& _processor);
		MidiPorts(MidiPorts&&) = delete;
		MidiPorts(const MidiPorts&) = delete;

		~MidiPorts();

		MidiPorts& operator = (const MidiPorts&) = delete;
		MidiPorts& operator = (MidiPorts&&) = delete;

		auto& getProcessor() const { return m_processor; }

		bool setMidiOutput(const std::string& _out);
		bool setMidiInput(const std::string& _in);

		std::string getInputId() const;
		std::string getOutputId() const;

		void saveChunkData(baseLib::BinaryStream& _binaryStream) const;
		void loadChunkData(baseLib::ChunkReader& _cr);

		void send(const synthLib::SMidiEvent& _message);

		// A whole patch transfer, each message one complete sysex message as its bytes. The sender thread sends them in
		// order, paced at MIDI wire speed plus 20 ms for the receiver to apply each one, and short messages sent meanwhile
		// go out between them. Completion runs on the sender thread with the count of messages handed to the port and
		// the total: equal when all went, fewer when the output closed, refused a message, or a message was not valid
		// sysex. False, with nothing sent and no completion, when the output is closed, another transfer is running, the
		// list is empty, or this platform's output cannot send sysex (canSendSysex)
		using TransferComplete = std::function<void(size_t, size_t)>;
		bool sendSysexTransfer(const std::vector<std::vector<uint8_t>>& _messages, TransferComplete _complete);

		void close();

		bool isMidiOutValid() const;
		// a patch transfer is available: macOS, whose MIDI output sends sysex. The Linux and Windows outputs send
		// short messages only
		bool canSendSysex() const;

		// sysex given to send() while an output is open: send() is called from the audio thread and sends short
		// messages only, so it counts sysex and drops it. A patch transfer goes through sendSysexTransfer instead
		uint64_t getDroppedSysexCount() const;

		// messages dropped because the send queue was full: send() never waits for a port that sends slower than it
		// is fed, as upstream's bounded ring
		uint64_t getDroppedQueueFullCount() const;
		static constexpr size_t SendQueueSize = 128;

		// tests: open an output the caller made (a stalled one, for example) as if setMidiOutput had opened it
		bool setMidiOutputForTest(std::unique_ptr<pulp::midi::MidiOutput> _out, const std::string& _id);
		// tests: called by the sender thread between reading a queued message and freeing its slot. Set it before
		// opening an output
		void setSenderPopHookForTest(std::function<void()> _hook);
		// tests: open an input the caller made (a fake one, for example) as if setMidiInput had opened it
		bool setMidiInputForTest(std::unique_ptr<pulp::midi::MidiInput> _in, const std::string& _id);
		// tests: called inside every input callback, while it counts as in flight; returning false ends the callback
		// there, before the processor. Set it before opening an input
		void setInputHookForTest(std::function<bool()> _hook);

		struct Impl;

	private:
		void closeInput();
		bool openInput(std::unique_ptr<pulp::midi::MidiInput> _in, const std::string& _id);

		Processor& m_processor;
		std::unique_ptr<Impl> m_impl;
	};
}
