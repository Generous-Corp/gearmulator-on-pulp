// Native OsTIrus Metal: OsTIrus's processor (virusJucePlugin, unchanged, through the Pulp shadows) as an AU v2 instrument,
// aumu Ntip PImp. The format adapter forwards buses, parameters, audio, MIDI, state and latency; without a
// measurement of the original's channel surface the SDK derives it from the processor's buses.

#include "gmAuInstrument.h"
#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"

#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in the product's processor

namespace
{
	std::unique_ptr<pulp::format::Processor> createNativeOsTIrusMetal()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{GM_VIRUS_AU_NAME, GM_PULP_VENDOR, GM_VIRUS_AU_BUNDLE, GM_VIRUS_PULP_VERSION,
				pulp::format::PluginCategory::Instrument, pulpPluginLib::gmFactsVirus(true), false, 500.0},
			[] { return gmCreateProcessor(); });
	}
}

// the factory symbol the bundle exports is <target>AUFactory: the class is NativeOsTIrusMetalAU
GM_AU_INSTRUMENT(NativeOsTIrusMetalAU, createNativeOsTIrusMetal)
