// The Pulp build's midiDevices (jucePluginEditorLib/midiDevices.h): the ports of Pulp's MIDI system, with the
// identifiers pluginLib::MidiPorts opens (pulpPluginLib/midiportsPulp.cpp). Without Pulp's MIDI system (the
// source-fallback build) there are no ports and nothing opens.

#include "jucePluginEditorLib/midiDevices.h"

#include "jucePluginLib/midiports.h"

#if GM_PULP_HAS_MIDI
#include <pulp/midi/device.hpp>
#endif

namespace jucePluginEditorLib::midiDevices
{
	namespace
	{
#if GM_PULP_HAS_MIDI
		std::vector<Device> toDevices(const std::vector<pulp::midi::MidiPortInfo>& _ports)
		{
			std::vector<Device> devices;
			devices.reserve(_ports.size());
			for (const auto& p : _ports)
				devices.push_back({p.id, p.name});
			return devices;
		}
#endif
	}

	std::vector<Device> getInputs()
	{
#if GM_PULP_HAS_MIDI
		if (auto system = pulp::midi::create_midi_system())
			return toDevices(system->enumerate_inputs());
#endif
		return {};
	}

	std::vector<Device> getOutputs()
	{
#if GM_PULP_HAS_MIDI
		if (auto system = pulp::midi::create_midi_system())
			return toDevices(system->enumerate_outputs());
#endif
		return {};
	}

#if GM_PULP_HAS_MIDI
	std::string getInputId(const pluginLib::MidiPorts& _ports) { return _ports.getInputId(); }
	std::string getOutputId(const pluginLib::MidiPorts& _ports) { return _ports.getOutputId(); }
	bool setInput(pluginLib::MidiPorts& _ports, const std::string& _identifier) { return _ports.setMidiInput(_identifier); }
	bool setOutput(pluginLib::MidiPorts& _ports, const std::string& _identifier) { return _ports.setMidiOutput(_identifier); }
#else
	std::string getInputId(const pluginLib::MidiPorts&) { return {}; }
	std::string getOutputId(const pluginLib::MidiPorts&) { return {}; }
	bool setInput(pluginLib::MidiPorts&, const std::string& _identifier) { return _identifier.empty(); }
	bool setOutput(pluginLib::MidiPorts&, const std::string& _identifier) { return _identifier.empty(); }
#endif
}
