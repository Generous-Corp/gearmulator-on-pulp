// Native Nodal Metal as an AU v2 instrument, aumu Nnmt PImp. The format adapter forwards buses, parameters, audio,
// MIDI, state and latency; GmHostSurfaceAU presents the parameters in the AU units the original presents.

#include "gmAuInstrument.h"
#include "nativeNodalMetal.h"

namespace
{
	std::unique_ptr<pulp::format::Processor> createNativeNodalMetal()
	{
		return nativeNodalMetal::create();
	}
}

// the factory symbol the bundle exports is <target>AUFactory: the class is NativeNodalMetalAU
GM_AU_INSTRUMENT_SURFACE(NativeNodalMetalAU, createNativeNodalMetal, pulpPluginLib::kGmNodalAuSurface)
