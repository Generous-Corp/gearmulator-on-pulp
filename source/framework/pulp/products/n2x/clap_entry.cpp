// Native Nodal Metal as a CLAP instrument (com.pulp.importer.native-nodal-metal) through the Pulp CLAP adapter, with
// the same processor and editor (UI gmPulpEditorUi, the CLAP contract GUI) as the AU.

#include "nativeNodalMetal.h"

#if GM_PULP_HAS_EDITOR
#include "gmEditorFactory.h"
#endif
#include <pulp/format/clap_entry.hpp>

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

PULP_CLAP_PLUGIN(createNativeNodalMetal)
