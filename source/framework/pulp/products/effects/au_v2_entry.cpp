// An effect product as an AU v2 music effect (aumf, as the original: its effects take MIDI), the class
// GM_FX_AU_CLASS. The format adapter forwards buses, parameters, audio, MIDI, state and latency; the host surface presents
// the parameters in the AU units the original presents.

#include "gmAuInstrument.h"
#include "gmEffectProduct.h"

namespace
{
	std::unique_ptr<pulp::format::Processor> createEffect()
	{
		return gmEffectProduct::create();
	}
}

// the factory symbol the bundle exports is <target>AUFactory: the class is <target>AU
#ifdef GM_FX_AU_SURFACE
GM_AU_EFFECT_SURFACE(GM_FX_AU_CLASS, createEffect, pulpPluginLib::GM_FX_AU_SURFACE)
#else
GM_AU_EFFECT(GM_FX_AU_CLASS, createEffect)
#endif
