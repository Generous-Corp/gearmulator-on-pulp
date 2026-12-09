#pragma once

// Native Nodal Metal's processor, shared by its format entry points: Nodal's processor (n2xJucePlugin, unchanged,
// through the Pulp shadows) behind the format adapter.

#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"

#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in n2xPluginProcessor.cpp

namespace nativeNodalMetal
{
	// stateCarriesParameters: the CLAP and VST3 entry points keep the parameter values in the processor's state (gmStateValues.h)
	inline std::unique_ptr<pulp::format::Processor> create(const bool _stateCarriesParameters = false)
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"NodalRed2x (Pulp)", GM_PULP_VENDOR, "com.pulp.importer.native-nodal-metal",
				GM_N2X_PULP_VERSION, pulp::format::PluginCategory::Instrument, pulpPluginLib::gmFactsNodal(), _stateCarriesParameters},
			[] { return gmCreateProcessor(); });
	}
}
