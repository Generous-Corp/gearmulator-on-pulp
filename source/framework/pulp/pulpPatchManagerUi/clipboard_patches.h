#pragma once

// The patches a clipboard text holds, read as the original reads it for "Paste from Clipboard"
// (jucePluginEditorLib PatchManager::getPatchesFromString over pluginLib::Clipboard): the product's own
// copy format, a JSON object naming the product (version 10315 or later, format 1) with the sysex as hex,
// or any other text with a sysex dump in hex from the first F0 to the last F7.

#include <cstdint>
#include <string>
#include <vector>

#include "jucePluginLib/patchdb/patchdbtypes.h"

#include "clipboard_text.h"	// sysexFromHexText, clipboardText, parseClipboardText

namespace pluginLib::patchManager
{
	class PatchManager;
}

namespace pulpPatchManagerUi
{
	// the sysex a clipboard text carries for the product named _productName
	std::vector<uint8_t> sysexFromClipboardText(const std::string& _productName, const std::string& _text);

	// the text the original puts on the clipboard for a patch ("Copy Patch to Clipboard"): its copy format,
	// JSON with the product, its version, format 1 and the sysex as lowercase hex in one line
	std::string clipboardTextForSysex(const std::string& _productName, const std::string& _version, uint32_t _versionNumber,
		const std::vector<uint8_t>& _sysex);

	std::vector<pluginLib::patchDB::PatchPtr> patchesFromClipboardText(pluginLib::patchManager::PatchManager& _db,
		const std::string& _productName, const std::string& _text);
}
