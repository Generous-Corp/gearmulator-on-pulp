#pragma once

// A group of a tree: Favourites, MIDI Banks, User, Data Sources, Categories,
// Tags, a product's custom tag group. Mirrors patchManagerRml::GroupNode and
// GroupTreeElem.

#include <map>
#include <set>
#include <string>
#include <vector>

#include "jucePluginEditorLib/patchmanager/types.h"
#include "jucePluginLib/patchdb/datasource.h"

#include "tree_node.h"

namespace pulpPatchManagerUi
{
	struct TagNode;
	struct DatasourceNode;

	using GroupType = jucePluginEditorLib::patchManager::GroupType;

	struct GroupNode : rml::TreeNode
	{
		using DatasourceItemPtr = std::shared_ptr<DatasourceNode>;
		using TagItemPtr = std::shared_ptr<TagNode>;

		GroupNode(PatchManagerUiRml& _pm, rml::Tree& _tree, const GroupType _type)
			: TreeNode(_tree), m_patchManager(_pm), m_type(_type)
		{
		}

		void updateFromDataSources(const std::vector<pluginLib::patchDB::DataSourceNodePtr>& _dataSources);
		void updateFromTags(const std::set<pluginLib::patchDB::Tag>& _tags);

		DatasourceItemPtr createItemForDataSource(const pluginLib::patchDB::DataSourceNodePtr& _ds);
		void removeDataSource(const pluginLib::patchDB::DataSourceNodePtr& _ds);

		TagItemPtr createSubItem(const pluginLib::patchDB::Tag& _tag);

		void validateParent(const pluginLib::patchDB::DataSourceNodePtr& _ds, const DatasourceItemPtr& _node);
		void validateParent(const TagItemPtr& _item);

		bool needsParentItem(const pluginLib::patchDB::DataSourceNodePtr& _ds) const;

		bool match(const DatasourceItemPtr& _ds) const;
		bool match(const TagItemPtr& _item) const;
		bool match(const std::string& _text) const;

		GroupType getGroupType() const { return m_type; }

		void processDirty(const std::set<pluginLib::patchDB::SearchHandle>& _searches);
		void onParentSearchChanged(const pluginLib::patchDB::SearchRequest& _searchRequest);

		bool setSelectedDatasource(const pluginLib::patchDB::DataSourceNodePtr& _ds);

		void setFilter(const std::string& _filter);
		DatasourceItemPtr getItem(const pluginLib::patchDB::DataSource& _ds) const;

	private:
		PatchManagerUiRml& m_patchManager;
		GroupType m_type;

		std::map<pluginLib::patchDB::DataSourceNodePtr, DatasourceItemPtr> m_itemsByDataSource;
		std::map<pluginLib::patchDB::Tag, TagItemPtr> m_itemsByTag;

		std::string m_filter;
	};

	class GroupTreeElem : public TreeElem
	{
	public:
		explicit GroupTreeElem(Tree& _tree) : TreeElem(_tree) {}

		void setNode(const rml::TreeNodePtr& _node) override;
		void onParentSearchChanged(const pluginLib::patchDB::SearchRequest& _parentSearchRequest) override;
		void openContextMenu(const Rml::Event& _event) override;

		GroupType getGroupType() const;

		// a closed group opens under a drag; Favourites takes patches (tag "Favourites", Shift removes it);
		// Data Sources takes files and folders as new sources (not from the temporary folder); User takes
		// files as new banks named after them
		bool canDrop(const Rml::Event& _event, const rml::DragSource* _source) override;
		bool canDropPatchList(const Rml::Event& _event, const Rml::Element* _source, const std::vector<pluginLib::patchDB::PatchPtr>& _patches) const override;
		bool canDropFiles(const Rml::Event& _event, const std::vector<std::string>& _files) override;
		void dropFiles(const Rml::Event& _event, const rml::FileDragData* _data, const std::vector<std::string>& _files) override;
		void dropPatches(const Rml::Event& _event, const PatchDragData* _data, const std::vector<pluginLib::patchDB::PatchPtr>& _patches) override;
	};
}
