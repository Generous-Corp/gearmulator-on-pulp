// Compile guard for the AU entry macros: every product's AU entry is one of GM_AU_INSTRUMENT, GM_AU_INSTRUMENT_SURFACE and
// GM_AU_EFFECT of gmAuInstrument.h, and a change to the shared host-surface class that breaks one of them breaks every
// product that uses it. This file and its two siblings expand each macro once, in the global namespace as a product does, so
// that such a change fails here, in the plug-in library's own build, and not only in the products that are not built with it.
// The objects are never linked into a plug-in.

#include "gmAuInstrument.h"

namespace
{
	std::unique_ptr<pulp::format::Processor> createGuarded()
	{
		return nullptr;
	}
}

GM_AU_INSTRUMENT_SURFACE(GmMacroGuardSurfaceAU, createGuarded, pulpPluginLib::kGmNodalAuSurface)
