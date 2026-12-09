#pragma once

// Jade behind the format adapter, and what its descriptor says about buses and MIDI (GmPluginInfo::facts), so a host's
// scan does not make the processor, which loads the ROMs and builds the device. The facts are the BusesProperties of
// jadeJucePlugin's processor constructor with JucePlugin_IsSynth set: the output "Out" only. It takes and sends MIDI
// (JucePlugin_WantsMidiInput, JucePlugin_ProducesMidiOutput). The plug-in's name, bundle ID and version are the
// target's (GM_JADE_PLUGIN_NAME, GM_JADE_BUNDLE_ID, GM_JADE_PULP_VERSION). JadeFX is an effect product
// (products/effects).

#include "gmFormatProcessor.h"

#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in JadeProcessor.cpp

namespace pulpPluginLib
{
	inline GmDescriptorFacts gmFactsJade()
	{
		GmDescriptorFacts f;
		f.outputs = {{"Out", 2}};
		return f;
	}

	// _stateCarriesParameters: the CLAP and VST3 state (see GmPluginInfo); the AU keeps its own class info
	inline std::unique_ptr<pulp::format::Processor> gmCreateJade(const bool _stateCarriesParameters)
	{
		return std::make_unique<GmFormatProcessor>(
			GmPluginInfo{GM_JADE_PLUGIN_NAME, GM_PULP_VENDOR, GM_JADE_BUNDLE_ID, GM_JADE_PULP_VERSION,
				pulp::format::PluginCategory::Instrument, gmFactsJade(), _stateCarriesParameters},
			[] { return gmCreateProcessor(); });
	}
}
