// Native OsTIrus Metal as a CLAP instrument (com.pulp.importer.native-ostirus-metal) through the Pulp CLAP adapter, with the same processor
// and editor (UI gmPulpEditorUi, the CLAP contract GUI) as the AU.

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
#include <pulp/format/clap_entry.hpp>

// the editor asks the host back for a size on the skin's aspect after an off-aspect frame drag (VST3, CLAP; AU v2 crops)
#if GM_PULP_HAS_EDITOR
static const bool g_gmAskBack = (pulpPluginLib::gmEditorAskBackOffAspectHostSizes(true), true);
#endif

PULP_CLAP_PLUGIN(createNativeOsTIrusMetal)
