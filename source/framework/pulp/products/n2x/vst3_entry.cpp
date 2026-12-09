// Native Nodal Metal as a VST3 instrument through the Pulp VST3 adapter (SingleComponentEffect), with the same
// processor and editor (UI gmPulpEditorUi, the VST3 contract view) as the AU and the CLAP. The class ID is fixed: derived
// once from the bundle ID and never changed, as hosts store it in sessions.

#include "nativeNodalMetal.h"

#if GM_PULP_HAS_EDITOR
#include "gmEditorFactory.h"
#endif
#include <pulp/format/vst3_entry.hpp>

// the editor asks the host back for a size on the skin's aspect after an off-aspect frame drag (VST3, CLAP; AU v2 crops)
#if GM_PULP_HAS_EDITOR
static const bool g_gmAskBack = (pulpPluginLib::gmEditorAskBackOffAspectHostSizes(true), true);
#endif

namespace
{
	std::unique_ptr<pulp::format::Processor> createNativeNodalMetal()
	{
		return nativeNodalMetal::create(true);
	}
}

static const Steinberg::FUID kNativeNodalMetalUid(0x5e3e0562, 0x6088da04, 0xf743ef30, 0x8a7fe2b9);

PULP_VST3_PLUGIN(kNativeNodalMetalUid, "NodalRed2x (Pulp)", "Instrument|Synth", GM_PULP_VENDOR, GM_N2X_PULP_VERSION, "", createNativeNodalMetal)
