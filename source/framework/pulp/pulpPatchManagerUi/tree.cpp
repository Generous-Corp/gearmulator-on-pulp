#include "tree.h"

#include "datasource_tree_node.h"
#include "patchmanager_ui_rml.h"
#include "tag_tree_node.h"

#include "jucePluginLib/patchmanager/patchmanager.h"

#include <algorithm>

namespace pulpPatchManagerUi
{
	using jucePluginEditorLib::patchManager::toGroupType;
	using jucePluginEditorLib::patchManager::toTagType;

	Tree::Tree(PatchManagerUiRml& _pm, Rml::Element* _treeElement, const Kind _kind) : m_pm(_pm), m_tree(_treeElement)
	{
		m_tree.setControllerFactory([this](const rml::TreeNodePtr& _node) -> std::unique_ptr<rml::ElemTreeNode>
		{
			if (dynamic_cast<GroupNode*>(_node.get()))
				return std::make_unique<GroupTreeElem>(*this);
			if (dynamic_cast<TagNode*>(_node.get()))
				return std::make_unique<TagTreeElem>(*this);
			return std::make_unique<DatasourceTreeElem>(*this);
		});

		auto& tree = m_tree.getTree();

		if (_kind == Kind::Tags)
		{
			tree.setEnableMultiSelect(true);
			tree.setAllowDeselectOnSecondClick(true);
		}
		else
		{
			tree.setAllowDeselectOnSecondClick(false);
		}

		m_onSelectionChanged.set(tree.evNodeSelectionChanged, [this](const rml::TreeNodePtr& _node, const bool _selected)
		{
			if (m_tree.getTree().isMultiSelectEnabled())
			{
				if (_selected)
					m_pm.addSelectedItem(*this, _node);
				else
					m_pm.removeSelectedItem(*this, _node);
			}
			else if (_selected)
			{
				m_pm.setSelectedItem(*this, _node);
			}
		});
	}

	Tree::~Tree()
	{
		m_onSelectionChanged.reset();
		m_tree.getTree().getRoot()->clear();
	}

	pluginLib::patchManager::PatchManager& Tree::getDB() const
	{
		return m_pm.getDB();
	}

	bool Tree::addGroup(const GroupType _type)
	{
		if (_type == GroupType::Invalid || m_groupItems.count(_type))
			return false;

		auto& tree = m_tree.getTree();
		auto item = std::make_shared<GroupNode>(m_pm, tree, _type);
		m_groupItems.insert({_type, item});
		tree.getRoot()->addChild(item);
		return true;
	}

	GroupItemPtr Tree::getGroupItem(const GroupType _group)
	{
		const auto it = m_groupItems.find(_group);
		return it != m_groupItems.end() ? it->second : nullptr;
	}

	void Tree::processDirty(const pluginLib::patchDB::Dirty& _dirty)
	{
		if (_dirty.dataSources)
			updateDataSources();

		for (const auto& tagType : _dirty.tags)
			updateTags(tagType);

		if (!_dirty.searches.empty())
		{
			for (const auto& [type, item] : m_groupItems)
				item->processDirty(_dirty.searches);
		}
	}

	void Tree::onParentSearchChanged(const pluginLib::patchDB::SearchRequest& _searchRequest) const
	{
		for (const auto& [type, node] : m_groupItems)
		{
			if (auto* elem = dynamic_cast<TreeElem*>(node->getElement()))
				elem->setParentSearchRequest(_searchRequest);
		}
	}

	bool Tree::setSelectedDatasource(const pluginLib::patchDB::DataSourceNodePtr& _ds)
	{
		// upstream returns false when a product has no Factory group, so on n2x a user bank cannot be
		// selected from here (spec 6, "known upstream gap"); kept as upstream behaves
		auto* item = getItemT<GroupNode>(GroupType::DataSources);
		if (!item)
			return false;
		if (item->setSelectedDatasource(_ds))
			return true;
		item = getItemT<GroupNode>(GroupType::Factory);
		if (!item)
			return false;
		if (item->setSelectedDatasource(_ds))
			return true;
		item = getItemT<GroupNode>(GroupType::LocalStorage);
		if (!item)
			return false;
		return item->setSelectedDatasource(_ds);
	}

	void Tree::setFilter(const std::string& _filter) const
	{
		for (const auto& [type, item] : m_groupItems)
			item->setFilter(_filter);
	}

	std::shared_ptr<DatasourceNode> Tree::getItem(const pluginLib::patchDB::DataSource& _ds) const
	{
		for (const auto& [type, item] : m_groupItems)
		{
			if (auto res = item->getItem(_ds))
				return res;
		}
		return {};
	}

	void Tree::updateDataSources()
	{
		auto* itemDs = getItemT<GroupNode>(GroupType::DataSources);
		auto* itemLocalStorage = getItemT<GroupNode>(GroupType::LocalStorage);
		auto* itemFactory = getItemT<GroupNode>(GroupType::Factory);
		auto* itemMidiBanks = getItemT<GroupNode>(GroupType::MidiBanks);

		if (!itemDs || !itemLocalStorage)
			return;

		std::vector<pluginLib::patchDB::DataSourceNodePtr> all, readOnly, storage, factory, midiBanks;
		getDB().getDataSources(all);

		for (const auto& ds : all)
		{
			if (ds->type == pluginLib::patchDB::SourceType::LocalStorage)
				storage.push_back(ds);
			else if (ds->type == pluginLib::patchDB::SourceType::Rom)
				factory.push_back(ds);
			else
				readOnly.push_back(ds);

			if (ds->midiBankNumber != pluginLib::patchDB::g_invalidMidiBankNumber)
				midiBanks.push_back(ds);
		}

		std::sort(midiBanks.begin(), midiBanks.end(), [](const auto& _a, const auto& _b) { return _a->midiBankNumber < _b->midiBankNumber; });

		itemDs->updateFromDataSources(readOnly);
		itemLocalStorage->updateFromDataSources(storage);
		if (itemFactory)
			itemFactory->updateFromDataSources(factory);
		if (itemMidiBanks)
			itemMidiBanks->updateFromDataSources(midiBanks);
	}

	void Tree::updateTags(const GroupType _type)
	{
		const auto tagType = toTagType(_type);
		if (tagType == pluginLib::patchDB::TagType::Invalid)
			return;
		auto item = getGroupItem(_type);
		if (!item)
			return;
		std::set<pluginLib::patchDB::Tag> tags;
		getDB().getTags(tagType, tags);
		item->updateFromTags(tags);
	}

	void Tree::updateTags(const pluginLib::patchDB::TagType _tag)
	{
		const auto groupType = toGroupType(_tag);
		if (groupType != GroupType::Invalid)
			updateTags(groupType);
	}
}
