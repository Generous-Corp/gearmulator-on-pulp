#include "datasource_tree_node.h"

#include "patchmanager_ui_rml.h"
#include "tree.h"

#include "jucePluginLib/patchmanager/patchmanager.h"

#include <cassert>
#include <map>

#include "baseLib/filesystem.h"

namespace pulpPatchManagerUi
{
	namespace
	{
		std::string getDataSourceTitle(const pluginLib::patchDB::DataSource& _ds)
		{
			switch (_ds.type)
			{
			case pluginLib::patchDB::SourceType::Rom:
			case pluginLib::patchDB::SourceType::LocalStorage:
				return _ds.name;
			case pluginLib::patchDB::SourceType::File:
			case pluginLib::patchDB::SourceType::Folder:
				{
					const auto& n = _ds.name;
					const auto idxA = n.find_first_of("\\/");
					const auto idxB = n.find_last_of("\\/");
					if (idxA != std::string::npos && idxB != std::string::npos && (idxB - idxA) > 1)
						return n.substr(0, idxA + 1) + ".." + n.substr(idxB);
					return n;
				}
			default:
				return {};
			}
		}

		std::string getDataSourceNodeTitle(const pluginLib::patchDB::DataSourceNodePtr& _ds)
		{
			if (_ds->origin == pluginLib::patchDB::DataSourceOrigin::Manual)
				return getDataSourceTitle(*_ds);

			auto t = getDataSourceTitle(*_ds);
			const auto pos = t.find_last_of("\\/");
			if (pos != std::string::npos)
				return t.substr(pos + 1);
			return t;
		}
	}

	std::string getDataSourceDisplayName(const pluginLib::patchDB::DataSourceNodePtr& _ds)
	{
		auto name = getDataSourceNodeTitle(_ds);
		if (_ds->midiBankNumber != pluginLib::patchDB::g_invalidMidiBankNumber)
			name += " [Bank " + std::to_string(_ds->midiBankNumber) + "]";
		return name;
	}

	std::string DatasourceNode::getText() const
	{
		return m_ds ? getDataSourceDisplayName(m_ds) : std::string();
	}

	uint32_t DatasourceNode::getMidiBankNumber() const
	{
		return m_ds ? m_ds->midiBankNumber : pluginLib::patchDB::g_invalidMidiBankNumber;
	}

	void DatasourceNode::refresh()
	{
		if (auto* elem = dynamic_cast<DatasourceTreeElem*>(getElement()))
			elem->setName(getDataSourceDisplayName(m_ds));
	}

	void DatasourceTreeElem::setNode(const rml::TreeNodePtr& _node)
	{
		TreeElem::setNode(_node);

		const auto* item = dynamic_cast<DatasourceNode*>(_node.get());
		if (!item)
			return;

		m_dataSource = item->getDatasource();
		if (!m_dataSource)
			return;

		setName(getDataSourceDisplayName(m_dataSource));

		pluginLib::patchDB::SearchRequest sr;
		sr.sourceNode = m_dataSource;
		search(std::move(sr));
	}

	void DatasourceTreeElem::openContextMenu(const Rml::Event& _event)
	{
		auto& pm = getPatchManager();
		auto& db = getDB();
		const auto ds = m_dataSource;
		if (!ds)
			return;

		PatchManagerUiRml::Menu menu;

		menu.push_back({"Refresh", [&db, ds] { db.refreshDataSource(ds); }});

		using pluginLib::patchDB::SourceType;

		if (ds->type == SourceType::File || ds->type == SourceType::Folder || ds->type == SourceType::LocalStorage)
		{
			menu.push_back({"Remove", [&db, ds] { db.removeDataSource(*ds); }});
			menu.push_back({"Reveal in File Browser", [&pm, &db, ds]
			{
				pm.revealFile(ds->type == SourceType::LocalStorage ? db.getLocalStorageFile(*ds) : ds->name);
			}});
		}

		if (ds->type == SourceType::LocalStorage)
		{
			menu.push_back({"Delete", [&pm, &db, ds]
			{
				pm.confirm("Patch Manager", "Are you sure that you want to delete your user bank named '" + ds->name + "'?", [&db, ds]
				{
					db.removeDataSource(*ds);
				});
			}});
			menu.push_back({"Rename...", [this, &pm, &db, ds]
			{
				pm.editInPlace(getElement(), ds->name, [&db, ds](const std::string& _newName)
				{
					db.renameDataSource(ds, _newName);
				});
			}});

			// the bank's patches as its search lists them
			std::vector<pluginLib::patchDB::PatchPtr> patches;
			if (const auto s = db.getSearch(getSearchHandle()))
				patches.assign(s->results.begin(), s->results.end());
			menu.push_back(pm.exportMenu("Export...", std::move(patches)));

			// offered only when the clipboard holds patches
			if (auto clipboard = pm.getClipboardPatches(); !clipboard.empty())
			{
				menu.push_back({});	// separator
				menu.push_back({"Paste from Clipboard", [&db, ds, clipboard]
				{
					db.copyPatchesToLocalStorage(ds, clipboard, -1);
				}});
			}
		}

		// MIDI bank assignment
		{
			menu.push_back({});	// separator

			const auto currentBank = ds->midiBankNumber;
			const bool hasBank = currentBank != pluginLib::patchDB::g_invalidMidiBankNumber;

			if (hasBank)
				menu.push_back({"Clear MIDI Bank (Bank " + std::to_string(currentBank) + ")", [&db, ds] { db.clearDataSourceMidiBankNumber(ds); }});

			menu.push_back({hasBank ? "Change MIDI Bank..." : "Assign MIDI Bank...", [this, &pm, &db, ds]
			{
				const auto current = ds->midiBankNumber;
				const auto initial = current != pluginLib::patchDB::g_invalidMidiBankNumber ? std::to_string(current) : std::string();
				pm.editInPlace(getElement(), initial, [&db, ds](const std::string& _value)
				{
					try
					{
						db.setDataSourceMidiBankNumber(ds, static_cast<uint32_t>(std::stoul(_value)));
					}
					catch (...) {}
				});
			}});
		}

		pm.showMenu(std::move(menu), _event);
	}

	std::unique_ptr<rml::DragData> DatasourceTreeElem::createDragData()
	{
		if (!m_dataSource || m_dataSource->patches.empty())
			return {};
		std::vector<pluginLib::patchDB::PatchPtr> patches(m_dataSource->patches.begin(), m_dataSource->patches.end());
		pluginLib::patchDB::DataSource::sortByProgram(patches);
		std::map<uint32_t, pluginLib::patchDB::PatchPtr> byPosition;
		uint32_t i = 0;
		for (auto& patch : patches)
			byPosition.insert({i++, patch});
		return std::make_unique<PatchDragData>(getPatchManager(), std::move(byPosition), baseLib::filesystem::getFilenameWithoutPath(m_dataSource->name));
	}

	bool DatasourceTreeElem::canDropFiles(const Rml::Event&, const std::vector<std::string>&)
	{
		return m_dataSource && m_dataSource->type == pluginLib::patchDB::SourceType::LocalStorage;
	}

	bool DatasourceTreeElem::canDropPatchList(const Rml::Event&, const Rml::Element*, const std::vector<pluginLib::patchDB::PatchPtr>&) const
	{
		return m_dataSource && m_dataSource->type == pluginLib::patchDB::SourceType::LocalStorage;
	}

	void DatasourceTreeElem::dropPatches(const Rml::Event& _event, const PatchDragData* _data, const std::vector<pluginLib::patchDB::PatchPtr>& _patches)
	{
		if (!m_dataSource || m_dataSource->type != pluginLib::patchDB::SourceType::LocalStorage)
			return;

		if (rml::helper::isShiftKey(_event))
		{
			getPatchManager().confirm("Confirmation needed", "Delete selected patches from bank?", [db = &getDB(), ds = m_dataSource, _patches]
			{
				db->removePatches(ds, _patches);
			});
			return;
		}

		getDB().copyPatchesToLocalStorage(m_dataSource, _patches, _data ? _data->getPart() : PatchDragData::InvalidPart);
	}
}
