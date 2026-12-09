// Native Vavra Metal: Vavra's processor (mqJucePlugin, unchanged, through the Pulp shadows) as an
// AU v2 instrument, aumu Nmqs PImp. The format adapter forwards buses, parameters, audio, MIDI, state
// and latency; GmHostSurfaceAU presents the parameters in the AU units the original presents.

#include "gmAuInstrument.h"
#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"

#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in PluginProcessor.cpp (mqJucePlugin)

namespace
{
	std::unique_ptr<pulp::format::Processor> createNativeVavraMetal()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"Vavra (Pulp)", GM_PULP_VENDOR, "com.pulp.importer.native-vavra-metal",
				GM_VAVRA_PULP_VERSION, pulp::format::PluginCategory::Instrument, pulpPluginLib::gmFactsMq()},
			[] { return gmCreateProcessor(); });
	}
}

// the factory symbol the bundle exports is <target>AUFactory: the class is NativeVavraMetalAU
GM_AU_INSTRUMENT(NativeVavraMetalAU, createNativeVavraMetal)
