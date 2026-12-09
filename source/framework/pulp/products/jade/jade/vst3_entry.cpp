// Native Jade Metal as a VST3 instrument through the Pulp VST3 adapter (SingleComponentEffect), with the same processor
// and editor (UI gmPulpEditorUi, the VST3 contract view) as the AU and the CLAP. The class ID is fixed (the MD5 of the
// bundle ID, taken once) and never changed, as hosts store it in sessions.

#include "jadeFacts.h"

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
	std::unique_ptr<pulp::format::Processor> createNativeJadeMetal()
	{
		return pulpPluginLib::gmCreateJade(true);
	}
}

static const Steinberg::FUID kNativeJadeMetalUid(0xb83946f4, 0x2a0a21f9, 0x691b49be, 0x825e18f3);

PULP_VST3_PLUGIN(kNativeJadeMetalUid, "Jade (Pulp)", "Instrument|Synth", GM_PULP_VENDOR, GM_JADE_PULP_VERSION, "", createNativeJadeMetal)
