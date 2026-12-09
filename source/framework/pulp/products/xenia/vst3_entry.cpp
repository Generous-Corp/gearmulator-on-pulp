// Xenia as a VST3 instrument through the Pulp VST3 adapter (SingleComponentEffect), with the same processor as the AU
// and the CLAP. The class ID is fixed: it was generated once and is never changed, as hosts store it in sessions.

#include "xenia.h"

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
	std::unique_ptr<pulp::format::Processor> createNativeXenia()
	{
		return nativeXenia::create(true);
	}
}

static const Steinberg::FUID kNativeXeniaMetalUid(0x40253d63, 0xb53c64e1, 0x8bb638ca, 0x27499656);

PULP_VST3_PLUGIN(kNativeXeniaMetalUid, "Xenia (Pulp)", "Instrument|Synth", GM_PULP_VENDOR, GM_XENIA_PULP_VERSION, "", createNativeXenia)
