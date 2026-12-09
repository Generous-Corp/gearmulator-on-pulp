#include "group_tree_node.h"

#include "datasource_tree_node.h"
#include "patchmanager_ui_rml.h"
#include "tag_tree_node.h"
#include "tree.h"

#include "jucePluginLib/patchmanager/patchmanager.h"

#include <algorithm>
#include <chrono>
#include <filesystem>

#include "baseLib/filesystem.h"
#include <unordered_set>

#include <RmlUi/Core/ScrollTypes.h>

namespace pulpPatchManagerUi
{
	using jucePluginEditorLib::patchManager::toSourceType;
	using jucePluginEditorLib::patchManager::toTagType;

	void GroupNode::updateFromDataSources(const std::vector<pluginLib::patchDB::DataSourceNodePtr>& _dataSources)
	{
		const std::unordered_set<pluginLib::patchDB::DataSourceNodePtr> dataSources(_dataSources.begin(), _dataSources.end());

		const auto previousItems = m_itemsByDataSource;

		for (const auto& [ds, item] : previousItems)
		{
			if (dataSources.find(ds) == dataSources.end())
				removeDataSource(ds);
		}

		for (const auto& d : _dataSources)
		{
			const auto itExisting = m_itemsByDataSource.find(d);

			if (itExisting != m_itemsByDataSource.end())
			{
				validateParent(itExisting->first, itExisting->second);
				itExisting->second->refresh();
				continue;
			}

			const auto oldCount = size();

			createItemForDataSource(d);

			// a group opens with its first item, except MIDI Banks (spec 3)
			if (size() == 1 && oldCount == 0 && getGroupType() != GroupType::Factory && getGroupType() != GroupType::MidiBanks)
				setOpened(true);
		}
	}

	void GroupNode::updateFromTags(const std::set<pluginLib::patchDB::Tag>& _tags)
	{
		for (auto it = m_itemsByTag.begin(); it != m_itemsByTag.end();)
		{
			const auto& tag = it->first;

			if (tag.empty())	// Uncategorized stays
			{
				++it;
				continue;
			}

			if (_tags.find(tag) == _tags.end())
			{
				it->second->removeFromParent();
				it = m_itemsByTag.erase(it);
			}
			else
			{
				++it;
			}
		}

		for (const auto& tag : _tags)
		{
			const auto itExisting = m_itemsByTag.find(tag);

			if (itExisting != m_itemsByTag.end())
			{
				validateParent(itExisting->second);
				continue;
			}

			const auto oldNumSubItems = size();

			createSubItem(tag);

			if (size() == 1 && oldNumSubItems == 0)
				setOpened(true);
		}
	}

	GroupNode::DatasourceItemPtr GroupNode::createItemForDataSource(const pluginLib::patchDB::DataSourceNodePtr& _ds)
	{
		const auto it = m_itemsByDataSource.find(_ds);
		if (it != m_itemsByDataSource.end())
			return it->second;

		auto node = std::make_shared<DatasourceNode>(getTree(), _ds);
		m_itemsByDataSource.insert({_ds, node});
		validateParent(_ds, node);
		return node;
	}

	void GroupNode::removeDataSource(const pluginLib::patchDB::DataSourceNodePtr& _ds)
	{
		const auto it = m_itemsByDataSource.find(_ds);
		if (it == m_itemsByDataSource.end())
			return;
		it->second->removeFromParent();
		m_itemsByDataSource.erase(it);
	}

	GroupNode::TagItemPtr GroupNode::createSubItem(const pluginLib::patchDB::Tag& _tag)
	{
		auto item = std::make_shared<TagNode>(m_patchManager, getTree(), m_type, _tag);

		validateParent(item);

		m_itemsByTag.insert({_tag, item});

		auto* childElem = dynamic_cast<TreeElem*>(item->getElement());
		auto* myElem = dynamic_cast<TreeElem*>(getElement());

		if (childElem && myElem)
			childElem->onParentSearchChanged(myElem->getParentSearchRequest());

		return item;
	}

	void GroupNode::validateParent(const pluginLib::patchDB::DataSourceNodePtr& _ds, const DatasourceItemPtr& _node)
	{
		rml::TreeNodePtr parentNeeded;

		if (needsParentItem(_ds))
		{
			parentNeeded = createItemForDataSource(_ds->getParent());
		}
		else if (match(_node))
		{
			parentNeeded = shared_from_this();
			if (auto* e = _node->getElement(); e && e->getElement())
				e->getElement()->RemoveProperty(Rml::PropertyId::Display);
		}
		else
		{
			if (auto* e = _node->getElement(); e && e->getElement())
				e->getElement()->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
		}

		const auto sortByBankNumber = m_type == GroupType::MidiBanks;

		_node->setParent(parentNeeded, [sortByBankNumber](const rml::TreeNodePtr& _a, const rml::TreeNodePtr& _b)
		{
			auto* a = dynamic_cast<DatasourceNode*>(_a.get());
			auto* b = dynamic_cast<DatasourceNode*>(_b.get());
			if (!a || !b)
				return false;
			if (sortByBankNumber)
				return a->getMidiBankNumber() < b->getMidiBankNumber();
			return a->getText() < b->getText();
		});
	}

	void GroupNode::validateParent(const TagItemPtr& _item)
	{
		const auto compareNodes = [](const rml::TreeNodePtr& _a, const rml::TreeNodePtr& _b)
		{
			auto* a = dynamic_cast<TagNode*>(_a.get());
			auto* b = dynamic_cast<TagNode*>(_b.get());
			if (!a || !b)
				return false;
			return a->getName() < b->getName();
		};

		// upstream parks a filtered-out tag below the root, hidden; it stays there with its search
		if (match(_item))
		{
			_item->setParent(shared_from_this(), compareNodes);
			if (auto* e = _item->getElement(); e && e->getElement())
				e->getElement()->RemoveProperty(Rml::PropertyId::Display);
		}
		else
		{
			_item->setParent(getTree().getRoot(), compareNodes);
			if (auto* e = _item->getElement(); e && e->getElement())
				e->getElement()->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
		}
	}

	bool GroupNode::needsParentItem(const pluginLib::patchDB::DataSourceNodePtr& _ds) const
	{
		if (!m_filter.empty())
			return false;
		if (m_type == GroupType::MidiBanks)
			return false;
		return _ds->hasParent() && _ds->origin != pluginLib::patchDB::DataSourceOrigin::Manual;
	}

	bool GroupNode::match(const DatasourceItemPtr& _ds) const
	{
		return m_filter.empty() || match(_ds->getText());
	}

	bool GroupNode::match(const TagItemPtr& _item) const
	{
		return m_filter.empty() || match(_item->getTag());
	}

	bool GroupNode::match(const std::string& _text) const
	{
		if (m_filter.empty())
			return true;
		return lowercase(_text).find(m_filter) != std::string::npos;
	}

	void GroupNode::processDirty(const std::set<pluginLib::patchDB::SearchHandle>& _searches)
	{
		if (auto* elem = dynamic_cast<TreeElem*>(getElement()))
			elem->processDirty(_searches);

		for (const auto& [ds, item] : m_itemsByDataSource)
			if (auto* elem = dynamic_cast<TreeElem*>(item->getElement()))
				elem->processDirty(_searches);

		for (const auto& [tag, item] : m_itemsByTag)
			if (auto* elem = dynamic_cast<TreeElem*>(item->getElement()))
				elem->processDirty(_searches);
	}

	void GroupNode::onParentSearchChanged(const pluginLib::patchDB::SearchRequest& _searchRequest)
	{
		for (const auto& [ds, item] : m_itemsByDataSource)
			if (auto* elem = dynamic_cast<TreeElem*>(item->getElement()))
				elem->setParentSearchRequest(_searchRequest);

		for (const auto& [tag, item] : m_itemsByTag)
			if (auto* elem = dynamic_cast<TreeElem*>(item->getElement()))
				elem->setParentSearchRequest(_searchRequest);
	}

	bool GroupNode::setSelectedDatasource(const pluginLib::patchDB::DataSourceNodePtr& _ds)
	{
		const auto it = m_itemsByDataSource.find(_ds);
		if (it == m_itemsByDataSource.end() || !it->second)
			return false;

		auto* node = it->second.get();
		node->setSelected(true, false);

		if (!node->isSelected())
			return false;

		node->makeVisible();

		m_patchManager.scrollIntoViewAfterLayout(node);
		return true;
	}

	void GroupNode::setFilter(const std::string& _filter)
	{
		if (m_filter == _filter)
			return;

		m_filter = _filter;

		const auto items = m_itemsByDataSource;
		for (const auto& [ds, item] : items)
			validateParent(ds, item);

		const auto tags = m_itemsByTag;
		for (const auto& [tag, item] : tags)
			validateParent(item);
	}

	GroupNode::DatasourceItemPtr GroupNode::getItem(const pluginLib::patchDB::DataSource& _ds) const
	{
		for (const auto& [ds, item] : m_itemsByDataSource)
		{
			if (*ds == _ds)
				return item;
		}
		return {};
	}

	// ---------------------------------------------------------------- GroupTreeElem

	void GroupTreeElem::setNode(const rml::TreeNodePtr& _node)
	{
		TreeElem::setNode(_node);

		const auto* item = dynamic_cast<GroupNode*>(_node.get());
		if (!item)
			return;

		const auto groupType = item->getGroupType();
		if (groupType == GroupType::Invalid)
			return;

		setName(getPatchManager().getGroupName(groupType));

		// the "+" on groups only (spec 3)
		switch (groupType)
		{
		case GroupType::DataSources:
			setCanAdd(true, "pm-add-folder.png");
			break;
		case GroupType::LocalStorage:
		case GroupType::Favourites:
		case GroupType::Categories:
		case GroupType::Tags:
			setCanAdd(true, "pm-add.png");
			break;
		default:
			setCanAdd(false);
			break;
		}

		onParentSearchChanged(getParentSearchRequest());
	}

	void GroupTreeElem::onParentSearchChanged(const pluginLib::patchDB::SearchRequest& _parentSearchRequest)
	{
		TreeElem::onParentSearchChanged(_parentSearchRequest);

		auto* node = dynamic_cast<GroupNode*>(getNode().get());
		if (!node)
			return;

		node->onParentSearchChanged(_parentSearchRequest);

		const auto sourceType = toSourceType(getGroupType());

		if (sourceType != pluginLib::patchDB::SourceType::Invalid)
		{
			auto req = _parentSearchRequest;
			req.sourceType = sourceType;
			search(std::move(req));
			return;
		}

		const auto tagType = toTagType(getGroupType());

		if (tagType != pluginLib::patchDB::TagType::Invalid)
		{
			auto req = _parentSearchRequest;
			// Categories has an "Uncategorized" child, it counts all patches regardless of tag
			if (getGroupType() != GroupType::Categories)
				req.anyTagOfType.insert(tagType);
			search(std::move(req));
			return;
		}

		setCountEnabled(false);
	}

	void GroupTreeElem::openContextMenu(const Rml::Event& _event)
	{
		auto& pm = getPatchManager();

		PatchManagerUiRml::Menu menu;

		const auto groupType = getGroupType();
		const auto tagType = toTagType(groupType);

		if (groupType == GroupType::DataSources)
		{
			menu.push_back({"Add folders...", [&pm]
			{
				pm.chooseFiles("Select Folders", true, [&pm](const std::vector<std::string>& _files)
				{
					for (const auto& f : _files)
					{
						pluginLib::patchDB::DataSource ds;
						ds.type = pluginLib::patchDB::SourceType::Folder;
						ds.name = f;
						ds.origin = pluginLib::patchDB::DataSourceOrigin::Manual;
						pm.getDB().addDataSource(ds);
					}
				});
			}});
			menu.push_back({"Add files...", [&pm]
			{
				pm.chooseFiles("Select Files", false, [&pm](const std::vector<std::string>& _files)
				{
					for (const auto& f : _files)
					{
						pluginLib::patchDB::DataSource ds;
						ds.type = pluginLib::patchDB::SourceType::File;
						ds.name = f;
						ds.origin = pluginLib::patchDB::DataSourceOrigin::Manual;
						pm.getDB().addDataSource(ds);
					}
				});
			}});
		}
		else if (groupType == GroupType::LocalStorage)
		{
			menu.push_back({"Create...", [this, &pm]
			{
				pm.editInPlace(getElement(), "Enter name...", [&pm](const std::string& _newName)
				{
					pluginLib::patchDB::DataSource ds;
					ds.name = _newName;
					ds.type = pluginLib::patchDB::SourceType::LocalStorage;
					ds.origin = pluginLib::patchDB::DataSourceOrigin::Manual;
					ds.timestamp = std::chrono::system_clock::now();
					pm.getDB().addDataSource(ds);
				});
			}});
		}

		if (tagType != pluginLib::patchDB::TagType::Invalid)
		{
			menu.push_back({"Add...", [this, &pm, tagType]
			{
				pm.editInPlace(getElement(), "Enter name...", [&pm, tagType](const std::string& _newText)
				{
					if (!_newText.empty())
						pm.getDB().addTag(tagType, _newText);
				});
			}});
		}

		pm.showMenu(std::move(menu), _event);
	}

	GroupType GroupTreeElem::getGroupType() const
	{
		const auto* node = dynamic_cast<GroupNode*>(getNode().get());
		return node ? node->getGroupType() : GroupType::Invalid;
	}

	bool GroupTreeElem::canDrop(const Rml::Event& _event, const rml::DragSource* _source)
	{
		if (getNode() && !getNode()->isOpened())
			getNode()->setOpened(true);
		return TreeElem::canDrop(_event, _source);
	}

	bool GroupTreeElem::canDropPatchList(const Rml::Event& _event, const Rml::Element* _source, const std::vector<pluginLib::patchDB::PatchPtr>& _patches) const
	{
		if (getGroupType() == GroupType::Favourites)
			return true;
		return TreeElem::canDropPatchList(_event, _source, _patches);
	}

	bool GroupTreeElem::canDropFiles(const Rml::Event& _event, const std::vector<std::string>& _files)
	{
		switch (getGroupType())
		{
		case GroupType::DataSources:
			{
				// a file dragged out of a temporary folder (another editor's export) is not a source to keep
				std::error_code ec;
				const auto temp = std::filesystem::temp_directory_path(ec).string();
				for (const auto& file : _files)
				{
					if (!temp.empty() && file.find(temp) == 0)
						return false;
				}
				return true;
			}
		case GroupType::LocalStorage:
			return true;
		default:
			return TreeElem::canDropFiles(_event, _files);
		}
	}

	void GroupTreeElem::dropFiles(const Rml::Event& _event, const rml::FileDragData* _data, const std::vector<std::string>& _files)
	{
		auto& db = getDB();

		if (getGroupType() == GroupType::DataSources)
		{
			for (const auto& file : _files)
			{
				pluginLib::patchDB::DataSource ds;
				ds.name = file;
				ds.type = baseLib::filesystem::isDirectory(file) ? pluginLib::patchDB::SourceType::Folder : pluginLib::patchDB::SourceType::File;
				ds.origin = pluginLib::patchDB::DataSourceOrigin::Manual;
				db.addDataSource(ds);
			}
			return;
		}

		if (getGroupType() == GroupType::LocalStorage)
		{
			for (const auto& file : _files)
			{
				auto patches = db.loadPatchesFromFiles(std::vector<std::string>{file});
				if (patches.empty())
					continue;

				pluginLib::patchDB::DataSource ds;
				ds.name = baseLib::filesystem::getFilenameWithoutPath(file);
				ds.type = pluginLib::patchDB::SourceType::LocalStorage;
				ds.origin = pluginLib::patchDB::DataSourceOrigin::Manual;

				db.addDataSource(ds, [&db, patches](const bool _success, const std::shared_ptr<pluginLib::patchDB::DataSourceNode>& _ds)
				{
					if (_success)
						db.copyPatchesToLocalStorage(_ds, patches, -1);
				});
			}
			return;
		}

		TreeElem::dropFiles(_event, _data, _files);
	}

	void GroupTreeElem::dropPatches(const Rml::Event& _event, const PatchDragData* _data, const std::vector<pluginLib::patchDB::PatchPtr>& _patches)
	{
		if (getGroupType() == GroupType::Favourites)
		{
			const auto tagType = toTagType(getGroupType());
			if (tagType != pluginLib::patchDB::TagType::Invalid)
			{
				constexpr const char* tag = "Favourites";
				getDB().addTag(tagType, tag);
				TagTreeElem::modifyTags(_event, getDB(), tagType, tag, _patches);
			}
			return;
		}
		TreeElem::dropPatches(_event, _data, _patches);
	}
}
