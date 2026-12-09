// Native Vavra Metal as a VST3 instrument through the Pulp VST3 adapter (SingleComponentEffect), with the same processor
// and editor (UI gmPulpEditorUi, the VST3 contract view) as the AU. The class ID is fixed: derived once from the bundle
// ID and never changed, as hosts store it in sessions.

#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"

#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in PluginProcessor.cpp (mqJucePlugin)

namespace
{
	std::unique_ptr<pulp::format::Processor> createNativeVavraMetal()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"Vavra (Pulp)", GM_PULP_VENDOR, "com.pulp.importer.native-vavra-metal",
				GM_VAVRA_PULP_VERSION, pulp::format::PluginCategory::Instrument, pulpPluginLib::gmFactsMq(), true},
			[] { return gmCreateProcessor(); });
	}
}

#if GM_PULP_HAS_EDITOR
#include "gmEditorFactory.h"
#endif
#include <pulp/format/vst3_entry.hpp>

// the editor asks the host back for a size on the skin's aspect after an off-aspect frame drag (VST3, CLAP; AU v2 crops)
#if GM_PULP_HAS_EDITOR
static const bool g_gmAskBack = (pulpPluginLib::gmEditorAskBackOffAspectHostSizes(true), true);
#endif

static const Steinberg::FUID kNativeVavraMetalUid(0xe1c65997, 0x4aea175a, 0x825e3681, 0x0c076cf0);

PULP_VST3_PLUGIN(kNativeVavraMetalUid, "Vavra (Pulp)", "Instrument|Synth", GM_PULP_VENDOR, GM_VAVRA_PULP_VERSION, "", createNativeVavraMetal)
