// Native Osirus Metal: Osirus's processor (virusJucePlugin, unchanged, through the Pulp shadows) as an AU v2 instrument,
// aumu NusV PImp. The format adapter forwards buses, parameters, audio, MIDI, state and latency; without a
// measurement of the original's channel surface the SDK derives it from the processor's buses.

#include "gmAuInstrument.h"
#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"

#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in the product's processor

namespace
{
	std::unique_ptr<pulp::format::Processor> createNativeOsirusMetal()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{GM_VIRUS_AU_NAME, GM_PULP_VENDOR, GM_VIRUS_AU_BUNDLE, GM_VIRUS_PULP_VERSION,
				pulp::format::PluginCategory::Instrument, pulpPluginLib::gmFactsVirus(false)},
			[] { return gmCreateProcessor(); });
	}
}

// the factory symbol the bundle exports is <target>AUFactory: the class is NativeOsirusMetalAU
GM_AU_INSTRUMENT(NativeOsirusMetalAU, createNativeOsirusMetal)
