#include "clipboard_patches.h"

#include "clipboard_text.h"

#include "jucePluginLib/patchmanager/patchmanager.h"

namespace pulpPatchManagerUi
{
	std::vector<uint8_t> sysexFromClipboardText(const std::string& _productName, const std::string& _text)
	{
		return parseClipboardText(_productName, _text).sysex;
	}

	std::string clipboardTextForSysex(const std::string& _productName, const std::string& _version, const uint32_t _versionNumber,
		const std::vector<uint8_t>& _sysex)
	{
		return clipboardText(_productName, _version, _versionNumber, {}, {}, _sysex);
	}

	std::vector<pluginLib::patchDB::PatchPtr> patchesFromClipboardText(pluginLib::patchManager::PatchManager& _db,
		const std::string& _productName, const std::string& _text)
	{
		const auto sysex = sysexFromClipboardText(_productName, _text);
		if (sysex.empty())
			return {};

		pluginLib::patchDB::DataList results;
		if (!_db.parseFileData(results, pluginLib::patchDB::Data(sysex.begin(), sysex.end()), {}))
			return {};

		std::vector<pluginLib::patchDB::PatchPtr> patches;
		for (auto& result : results)
		{
			if (auto patch = _db.createPatch(std::move(result), {}))
				patches.push_back(std::move(patch));
		}
		return patches;
	}
}
