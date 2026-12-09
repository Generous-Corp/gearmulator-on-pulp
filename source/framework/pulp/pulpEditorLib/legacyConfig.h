#pragma once

// Where a product's settings file lived before it moved into the data folder (EMU-165), and its move to
// the new place: what the original build's file options and initConfigFile() do, as measured against that build.

#include "jucePluginEditorLib/pluginProcessor.h"

#include <string>

namespace jucePluginEditorLib::legacyConfig
{
	// what Processor::legacyConfigOptions(_appName) returns
	Processor::LegacyConfigOptions optionsFor(const char* _appName);

	// macOS: ~/Library/<osxLibrarySubFolder>/<folderName>/<applicationName><filenameSuffix>. Measured only for
	// options as legacyConfigOptions() builds them (folder and application name equal). Empty on other
	// Windows, which keeps its settings where they are until measured there. Linux: ~/<folderName>/<applicationName><filenameSuffix>.
	std::string defaultFile(const Processor::LegacyConfigOptions& _o);

	// The Pulp test product's own folder for what it writes, beside the original's data folder:
	// ".../The Usual Suspects/NodalRed2x/" becomes ".../The Usual Suspects/NodalRed2x.pulp/"
	std::string testProductFolder(const std::string& _dataFolder);

	// If _oldFile exists: copies it to _newFile (creating its folders) and deletes it. Returns the file to use:
	// _newFile, or _oldFile if the copy failed.
	std::string migrate(const std::string& _oldFile, const std::string& _newFile);
}
