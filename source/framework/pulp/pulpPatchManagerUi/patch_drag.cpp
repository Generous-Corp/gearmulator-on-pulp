#include "patch_drag.h"

#include "jucePluginLib/patchmanager/patchmanager.h"

#include "patchmanager_ui_rml.h"

namespace pulpPatchManagerUi
{
	PatchDragData::PatchDragData(PatchManagerUiRml& _pm, const int _part, std::string _name)
		: m_pm(_pm), m_part(_part), m_name(std::move(_name))
	{
	}

	PatchDragData::PatchDragData(PatchManagerUiRml& _pm, std::map<uint32_t, pluginLib::patchDB::PatchPtr>&& _patches, std::string _name)
		: m_pm(_pm), m_patches(std::move(_patches)), m_name(std::move(_name))
	{
	}

	const std::map<uint32_t, pluginLib::patchDB::PatchPtr>& PatchDragData::getPatches() const
	{
		if (m_patches.empty() && isPartValid())
		{
			if (auto patch = m_pm.getDB().requestPatchForPart(static_cast<uint32_t>(m_part)))
				m_patches.insert({static_cast<uint32_t>(m_part), std::move(patch)});
		}
		return m_patches;
	}

	std::vector<pluginLib::patchDB::PatchPtr> PatchDragData::getPatchList() const
	{
		std::vector<pluginLib::patchDB::PatchPtr> patches;
		for (const auto& [_, patch] : getPatches())
			patches.push_back(patch);
		return patches;
	}

	std::string PatchDragData::getExportFileName(const std::string& _productName) const
	{
		const auto& patches = getPatches();

		std::string name;
		if (patches.size() == 1)
		{
			name = patches.begin()->second->getName();
			while (!name.empty() && name.back() == ' ')
				name.pop_back();
		}
		else if (!m_name.empty())
		{
			name = m_name;
		}
		else
		{
			name = std::to_string(patches.size()) + " patches";
		}

		for (auto& c : name)
		{
			if (std::string_view("\\/:?\"<>|").find(c) != std::string_view::npos)
				c = '_';
		}
		return _productName + " - " + name + ".mid";
	}

	bool PatchDragData::getFilesForExport(std::vector<std::string>& _files, bool& _filesAreTemporary)
	{
		const auto patches = getPatchList();
		if (patches.empty())
			return false;
		std::string path;
		if (!m_pm.writeDragFile(getExportFileName(m_pm.getProductName()), patches, path))
			return false;
		_files.push_back(path);
		_filesAreTemporary = true;
		return true;
	}

	const PatchDragData* PatchDragData::fromData(const rml::DragData* _data)
	{
		return dynamic_cast<const PatchDragData*>(_data);
	}

	const PatchDragData* PatchDragData::fromSource(const rml::DragSource* _source)
	{
		return _source ? fromData(_source->getDragData()) : nullptr;
	}

	std::vector<pluginLib::patchDB::PatchPtr> PatchDragData::patchesOf(const rml::DragSource* _source)
	{
		const auto* data = fromSource(_source);
		return data ? data->getPatchList() : std::vector<pluginLib::patchDB::PatchPtr>{};
	}
}
