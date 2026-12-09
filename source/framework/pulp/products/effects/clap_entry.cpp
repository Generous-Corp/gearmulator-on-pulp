// An effect product as a CLAP audio effect through the Pulp CLAP adapter, with the same processor and editor
// (UI gmPulpEditorUi, the CLAP contract GUI) as the AU.

#include "gmEffectProduct.h"

#if GM_PULP_HAS_EDITOR
#include "gmEditorFactory.h"
#endif
#include <pulp/format/clap_entry.hpp>

// the editor asks the host back for a size on the skin's aspect after an off-aspect frame drag (VST3, CLAP; AU v2 crops)
#if GM_PULP_HAS_EDITOR
static const bool g_gmAskBack = (pulpPluginLib::gmEditorAskBackOffAspectHostSizes(true), true);
#endif

namespace
{
	std::unique_ptr<pulp::format::Processor> createEffect()
	{
		return gmEffectProduct::create(true);
	}
}

PULP_CLAP_PLUGIN(createEffect)
