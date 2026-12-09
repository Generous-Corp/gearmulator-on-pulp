// Native JE8086 Metal as a CLAP instrument (com.pulp.importer.native-je8086-metal) through the Pulp CLAP adapter, with the same processor
// and editor (UI gmPulpEditorUi, the CLAP contract GUI) as the AU.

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
#include <pulp/format/clap_entry.hpp>

// the editor asks the host back for a size on the skin's aspect after an off-aspect frame drag (VST3, CLAP; AU v2 crops)
#if GM_PULP_HAS_EDITOR
static const bool g_gmAskBack = (pulpPluginLib::gmEditorAskBackOffAspectHostSizes(true), true);
#endif

PULP_CLAP_PLUGIN(createNativeJE8086Metal)
