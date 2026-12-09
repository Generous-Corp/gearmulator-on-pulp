// An effect product as a VST3 effect through the Pulp VST3 adapter, with the same processor and editor (UI gmPulpEditorUi,
// the VST3 contract view) as the AU and the CLAP. The class ID (GM_FX_UID, four words) is fixed: derived once from the
// product and never changed, as hosts store it in sessions.

#include "gmEffectProduct.h"

#if GM_PULP_HAS_EDITOR
#include "gmEditorFactory.h"
#endif
#include <pulp/format/vst3_entry.hpp>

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

static const Steinberg::FUID kEffectUid(GM_FX_UID);

PULP_VST3_PLUGIN(kEffectUid, GM_FX_NAME, "Fx", GM_PULP_VENDOR, GM_FX_VERSION, "", createEffect)
