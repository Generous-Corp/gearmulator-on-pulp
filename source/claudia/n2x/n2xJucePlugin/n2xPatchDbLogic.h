#pragma once

#include <string>

#include "jucePluginLib/patchdb/patchdbtypes.h"

namespace pluginLib
{
	class FileType;
	enum class ExportType : uint8_t;
}

namespace n2xJucePlugin::patchDbLogic
{
	// The parts of the n2x patch manager that turn sysex into patch database
	// entries and back. They depend on n2xLib and the patch database only, so a
	// build without JUCE can share them with the plug-in's PatchManager.

	bool isValidPatchDump(const pluginLib::patchDB::Data& _sysex);
	std::string getPatchName(const pluginLib::patchDB::Data& _sysex, const std::string& _defaultPatchName = {});

	// Creates a patch with name, program, bank, derived tags and hash, or nullptr
	// when the sysex is not a valid single or multi dump
	pluginLib::patchDB::PatchPtr initializePatch(pluginLib::patchDB::Data&& _sysex, const std::string& _defaultPatchName);

	pluginLib::patchDB::Data applyModifications(const pluginLib::patchDB::PatchPtr& _patch, const pluginLib::FileType& _fileType, pluginLib::ExportType _exportType);
}
