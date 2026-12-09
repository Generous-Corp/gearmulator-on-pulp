#pragma once

#include <string>
#include <vector>

namespace pluginLib
{
	class MidiPorts;
}

namespace jucePluginEditorLib::midiDevices
{
	// The hardware MIDI ports of the system and the plug-in's choice of them, without naming the frontend's
	// MIDI system. Implemented once per frontend (midiDevicesJuce.cpp: JUCE's MidiInput and MidiOutput)

	struct Device
	{
		std::string identifier;	// what pluginLib::MidiPorts stores and opens
		std::string name;		// what the menu shows
	};

	std::vector<Device> getInputs();
	std::vector<Device> getOutputs();

	std::string getInputId(const pluginLib::MidiPorts& _ports);
	std::string getOutputId(const pluginLib::MidiPorts& _ports);

	// an empty identifier closes the port; false if the port did not open
	bool setInput(pluginLib::MidiPorts& _ports, const std::string& _identifier);
	bool setOutput(pluginLib::MidiPorts& _ports, const std::string& _identifier);
}
