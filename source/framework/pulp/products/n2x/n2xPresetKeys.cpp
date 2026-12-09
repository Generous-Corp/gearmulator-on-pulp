// Nodal turns on the editor's preset step keys (plain Up or [ for the previous preset, Down or ] for the next) for
// the image this file is linked into; the other products do not link it and keep the host's keys until a field or a
// list takes focus.
#include "gmEditorFactory.h"

namespace
{
	const bool g_presetStepKeysOn = (pulpPluginLib::gmEditorPresetStepKeys(true), true);
}
