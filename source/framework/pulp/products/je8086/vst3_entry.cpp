// Native JE8086 Metal as a VST3 instrument through the Pulp VST3 adapter (SingleComponentEffect), with the same processor
// and editor (UI gmPulpEditorUi, the VST3 contract view) as the AU. The class ID is fixed: derived once from the bundle
// ID and never changed, as hosts store it in sessions.

#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"

#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in jePluginProcessor.cpp

namespace
{
	std::unique_ptr<pulp::format::Processor> createNativeJE8086Metal()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"JE8086 (Pulp)", GM_PULP_VENDOR, "com.pulp.importer.native-je8086-metal",
				GM_JE_PULP_VERSION, pulp::format::PluginCategory::Instrument, pulpPluginLib::gmFactsJe(), true},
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

static const Steinberg::FUID kNativeJE8086MetalUid(0xd36d0d4c, 0xd8591f16, 0x6f648eed, 0x98da1e42);

PULP_VST3_PLUGIN(kNativeJE8086MetalUid, "JE8086 (Pulp)", "Instrument|Synth", GM_PULP_VENDOR, GM_JE_PULP_VERSION, "", createNativeJE8086Metal)
