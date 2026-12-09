#pragma once

// One of the two patch manager trees. Mirrors patchManagerRml::Tree,
// DatasourceTree (single selection, no deselect on second click) and TagsTree
// (multi selection with Cmd/Ctrl, second click deselects).

#include <memory>
#include <unordered_map>

#include "jucePluginEditorLib/patchmanager/types.h"
#include "jucePluginLib/patchdb/patchdbtypes.h"

#include "group_tree_node.h"
#include "rml_elem_tree.h"

namespace pluginLib::patchManager
{
	class PatchManager;
}

namespace pulpPatchManagerUi
{
	class PatchManagerUiRml;
	struct DatasourceNode;

	using GroupItemPtr = std::shared_ptr<GroupNode>;

	class Tree
	{
	public:
		enum class Kind { DataSources, Tags };

		Tree(PatchManagerUiRml& _pm, Rml::Element* _treeElement, Kind _kind);
		virtual ~Tree();

		PatchManagerUiRml& getPatchManager() const { return m_pm; }
		pluginLib::patchManager::PatchManager& getDB() const;

		rml::ElemTree& getElemTree() { return m_tree; }
		bool isValid() const { return m_tree.getElement() != nullptr; }

		bool addGroup(GroupType _type);
		GroupItemPtr getGroupItem(GroupType _group);

		void processDirty(const pluginLib::patchDB::Dirty& _dirty);

		void onParentSearchChanged(const pluginLib::patchDB::SearchRequest& _searchRequest) const;

		bool setSelectedDatasource(const pluginLib::patchDB::DataSourceNodePtr& _ds);

		void setFilter(const std::string& _filter) const;

		std::shared_ptr<DatasourceNode> getItem(const pluginLib::patchDB::DataSource& _ds) const;

	private:
		template<typename T> T* getItemT(const GroupType _group)
		{
			const auto item = getGroupItem(_group);
			return item ? dynamic_cast<T*>(item.get()) : nullptr;
		}

		void updateDataSources();
		void updateTags(GroupType _type);
		void updateTags(pluginLib::patchDB::TagType _tag);

		PatchManagerUiRml& m_pm;
		rml::ElemTree m_tree;
		std::unordered_map<GroupType, GroupItemPtr> m_groupItems;
		baseLib::EventListener<rml::TreeNodePtr, bool> m_onSelectionChanged;
	};
}
