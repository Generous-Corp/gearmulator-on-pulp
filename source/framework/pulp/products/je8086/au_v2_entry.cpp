// Native JE8086 Metal: JE-8086's processor (jeJucePlugin, unchanged, through the Pulp shadows) as an
// AU v2 instrument, aumu Njpv PImp. The format adapter forwards buses, parameters, audio, MIDI, state
// and latency; GmHostSurfaceAU presents the parameters in the AU units the original presents.

#include "gmAuInstrument.h"
#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"

#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in jePluginProcessor.cpp

namespace
{
	std::unique_ptr<pulp::format::Processor> createNativeJE8086Metal()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"JE8086 (Pulp)", GM_PULP_VENDOR, "com.pulp.importer.native-je8086-metal",
				GM_JE_PULP_VERSION, pulp::format::PluginCategory::Instrument, pulpPluginLib::gmFactsJe()},
			[] { return gmCreateProcessor(); });
	}
}

// the factory symbol the bundle exports is <target>AUFactory: the class is NativeJE8086MetalAU
GM_AU_INSTRUMENT(NativeJE8086MetalAU, createNativeJE8086Metal)
