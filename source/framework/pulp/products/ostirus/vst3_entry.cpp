// Native OsTIrus Metal as a VST3 instrument through the Pulp VST3 adapter (SingleComponentEffect), with the same processor
// and editor (UI gmPulpEditorUi, the VST3 contract view) as the AU. The class ID is fixed: derived once from the bundle
// ID and never changed, as hosts store it in sessions.

#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"

#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in the product's processor

namespace
{
	std::unique_ptr<pulp::format::Processor> createNativeOsTIrusMetal()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{GM_VIRUS_AU_NAME, GM_PULP_VENDOR, GM_VIRUS_AU_BUNDLE,
				GM_VIRUS_PULP_VERSION, pulp::format::PluginCategory::Instrument, pulpPluginLib::gmFactsVirus(true), true, 500.0},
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

static const Steinberg::FUID kNativeOsTIrusMetalUid(0xdfb7161a, 0xb0084c1c, 0x5f7879da, 0xe50914a5);

PULP_VST3_PLUGIN(kNativeOsTIrusMetalUid, GM_VIRUS_AU_NAME, "Instrument|Synth", GM_PULP_VENDOR, GM_VIRUS_PULP_VERSION, "", createNativeOsTIrusMetal)
