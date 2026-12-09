// Xenia as an AU v2 instrument, aumu Nxen PImp. The format adapter forwards buses, parameters, audio, MIDI, state and
// latency; the channel capabilities and layouts are the stock AU's, as measured.

#include "gmAuInstrument.h"
#include "xenia.h"

namespace
{
	std::unique_ptr<pulp::format::Processor> createNativeXenia()
	{
		return nativeXenia::create();
	}
}

// the factory symbol the bundle exports is <target>AUFactory: the class is NativeXeniaMetalAU
GM_AU_INSTRUMENT_SURFACE(NativeXeniaMetalAU, createNativeXenia, pulpPluginLib::kGmXeniaAuSurface)
