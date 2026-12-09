#pragma once

// What a drag of patches carries: patches by their position in the list or bank they
// come from, or a part of the editor whose patch is asked for when it is needed.
// Mirrors jucePluginEditorLib::patchManager::SavePatchDesc.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "jucePluginLib/patchdb/patchdbtypes.h"

#include "rml_drag.h"

namespace pluginLib::patchManager
{
	class PatchManager;
}

namespace pulpPatchManagerUi
{
	class PatchManagerUiRml;

	class PatchDragData final : public rml::DragData
	{
	public:
		static constexpr int InvalidPart = -1;

		PatchDragData(PatchManagerUiRml& _pm, int _part, std::string _name = {});
		PatchDragData(PatchManagerUiRml& _pm, std::map<uint32_t, pluginLib::patchDB::PatchPtr>&& _patches, std::string _name = {});

		int getPart() const { return m_part; }
		bool isPartValid() const { return m_part != InvalidPart; }

		// the patches, in the order of their positions; a part's patch is requested on first use
		const std::map<uint32_t, pluginLib::patchDB::PatchPtr>& getPatches() const;
		bool hasPatches() const { return !getPatches().empty(); }
		std::vector<pluginLib::patchDB::PatchPtr> getPatchList() const;

		const std::string& getName() const { return m_name; }

		// "<product> - <name>.mid": one patch is named after itself (trailing blanks removed), several after
		// the drag's name or "<n> patches"; \ / : ? " < > | become _
		std::string getExportFileName(const std::string& _productName) const;

		bool canExportAsFiles() const override { return hasPatches(); }
		bool getFilesForExport(std::vector<std::string>& _files, bool& _filesAreTemporary) override;

		static const PatchDragData* fromData(const rml::DragData* _data);
		static const PatchDragData* fromSource(const rml::DragSource* _source);
		static std::vector<pluginLib::patchDB::PatchPtr> patchesOf(const rml::DragSource* _source);

	private:
		PatchManagerUiRml& m_pm;
		int m_part = InvalidPart;
		mutable std::map<uint32_t, pluginLib::patchDB::PatchPtr> m_patches;
		std::string m_name;
	};
}
