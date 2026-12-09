// Native Vavra Metal as a CLAP instrument (com.pulp.importer.native-vavra-metal) through the Pulp CLAP adapter, with the same processor
// and editor (UI gmPulpEditorUi, the CLAP contract GUI) as the AU.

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
#include <pulp/format/clap_entry.hpp>

// the editor asks the host back for a size on the skin's aspect after an off-aspect frame drag (VST3, CLAP; AU v2 crops)
#if GM_PULP_HAS_EDITOR
static const bool g_gmAskBack = (pulpPluginLib::gmEditorAskBackOffAspectHostSizes(true), true);
#endif

PULP_CLAP_PLUGIN(createNativeVavraMetal)
