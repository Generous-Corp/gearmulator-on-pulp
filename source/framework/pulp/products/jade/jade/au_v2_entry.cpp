// Native Jade Metal as an AU v2 instrument, aumu Njad PImp. The format adapter forwards buses, parameters, audio, MIDI,
// state and latency; GmHostSurfaceAU presents the parameters in the AU units the original presents. Channels: the
// original's AU reports the one capability [0, 2] (au_effect_probe on stock 2.2.29 Jade), where the processor's buses
// alone would add [0, 1].

#include "gmAuInstrument.h"
#include "jadeFacts.h"

namespace
{
	constexpr AUChannelInfo kJadeCapabilities[] = {{0, 2}};
	constexpr pulpPluginLib::GmAuChannelSurface kJadeAuSurface{kJadeCapabilities, 1, false};

	std::unique_ptr<pulp::format::Processor> createNativeJadeMetal()
	{
		return pulpPluginLib::gmCreateJade(false);
	}
}

// the factory symbol the bundle exports is <target>AUFactory: the class is NativeJadeMetalAU
GM_AU_INSTRUMENT_SURFACE(NativeJadeMetalAU, createNativeJadeMetal, kJadeAuSurface)
