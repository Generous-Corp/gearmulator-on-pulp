#pragma once

// Xenia's processor, shared by its format entry points: Xenia's processor (xtJucePlugin, through the Pulp shadows)
// behind the format adapter.

#include "gmFormatProcessor.h"

#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in PluginProcessor.cpp

namespace nativeXenia
{
	// What the descriptor says: the processor's BusesProperties with JucePlugin_IsSynth set (input "Input", outputs
	// "Output" and "Out 2", all stereo), and MIDI in and out.
	inline pulpPluginLib::GmDescriptorFacts facts()
	{
		pulpPluginLib::GmDescriptorFacts f;
		f.inputs = {{"Input", 2}};
		f.outputs = {{"Output", 2}, {"Out 2", 2}};
		return f;
	}

	// stateCarriesParameters: the CLAP and VST3 entry points keep the parameter values in the processor's state (gmStateValues.h)
	inline std::unique_ptr<pulp::format::Processor> create(const bool _stateCarriesParameters = false)
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"Xenia (Pulp)", GM_PULP_VENDOR, "com.pulp.importer.native-xenia-metal",
				GM_XENIA_PULP_VERSION, pulp::format::PluginCategory::Instrument, facts(), _stateCarriesParameters},
			[] { return gmCreateProcessor(); });
	}
}
