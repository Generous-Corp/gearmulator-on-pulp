#pragma once

// The Pulp build's settings file: jucePluginEditorLib::Config over pulp::state::XmlPropertiesFile, the
// same file and format the original build reads and writes. Typed values keep the original build's text forms
// (configText.h, measured by tools/pulp/n6b2-config).
//
// A file that does not parse is not overwritten: XmlPropertiesFile copies it to <file>.bak, the settings
// start empty, and saveIfNeeded() writes nothing and returns false until the next start. Without
// XmlPropertiesFile in the build (GM_PULP_HAS_XML_PROPERTIES unset) the settings live in memory only.
// Not thread-safe: the message thread reads and writes it, never the audio thread.

#include "jucePluginEditorLib/config.h"

#include <memory>
#include <string>

namespace jucePluginEditorLib
{
	std::unique_ptr<Config> createConfigPulp(const std::string& _file);
}
