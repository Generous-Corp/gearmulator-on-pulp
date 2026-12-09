#pragma once

// An effect product's processor, shared by its format entry points: the product's processor (its JucePlugin folder,
// through the Pulp shadows) behind the format adapter. One header for every effect; each target's definitions say which:
//   GM_FX_NAME      the plug-in's name ("CandyVerb (Pulp)")
//   GM_FX_BUNDLE    the bundle identifier
//   GM_FX_VERSION   the version text
//   GM_FX_IN, GM_FX_OUT  the names of its input and output bus
//   GM_FX_TAIL      its tail in seconds (the processor's getTailLengthSeconds)
//   GM_FX_HOST_WRITES  optional: parameter changes a second the device takes (GmPluginInfo::hostWritesPerSecond), default none

#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"

#include <cmath>
#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in the product's processor

#ifndef GM_FX_HOST_WRITES
#define GM_FX_HOST_WRITES 0.0
#endif

namespace gmEffectProduct
{
	// the buses of the product's processor constructor (stereo in, stereo out), and the MIDI the original build's effects have
	inline pulpPluginLib::GmDescriptorFacts facts()
	{
		pulpPluginLib::GmDescriptorFacts f;
		f.inputs = {{GM_FX_IN, 2}};
		f.outputs = {{GM_FX_OUT, 2}};
		f.acceptsMidi = true;
		f.producesMidi = true;
		f.tailSeconds = GM_FX_TAIL;
		return f;
	}

	// stateCarriesParameters: the CLAP and VST3 entry points keep the parameter values in the processor's state (gmStateValues.h)
	inline std::unique_ptr<pulp::format::Processor> create(const bool _stateCarriesParameters = false)
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{GM_FX_NAME, GM_PULP_VENDOR, GM_FX_BUNDLE, GM_FX_VERSION,
				pulp::format::PluginCategory::Effect, facts(), _stateCarriesParameters, GM_FX_HOST_WRITES},
			[] { return gmCreateProcessor(); });
	}
}
