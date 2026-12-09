#include "patchmanager_ui_rml.h"

#include "clipboard_patches.h"

#include "rml_color_picker.h"
#include <RmlUi/Core/ElementDocument.h>
#include "rml_inplace_editor.h"
#include "rml_menu.h"

#include "datasource_tree_node.h"
#include "tag_tree_node.h"

#include "jucePluginLib/patchmanager/patchmanager.h"

#include <algorithm>
#include <cctype>

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/ScrollTypes.h>

namespace pulpPatchManagerUi
{
	using jucePluginEditorLib::patchManager::toGroupType;

	std::string lowercase(const std::string& _s)
	{
		auto t = _s;
		std::transform(t.begin(), t.end(), t.begin(), [](const unsigned char _c) { return static_cast<char>(std::tolower(_c)); });
		return t;
	}

	// a search input: lowercase substring filter for a tree or the list (spec 3, 4)
	class PatchManagerUiRml::SearchInput final : public Rml::EventListener
	{
	public:
		SearchInput(Rml::Element* _input, std::function<void(const std::string&)> _onText)
			: m_input(_input), m_onText(std::move(_onText))
		{
			if (m_input)
			{
				m_input->SetAttribute("data-pm", "1");
				m_input->AddEventListener(Rml::EventId::Change, this);
			}
		}

		~SearchInput() override
		{
			if (m_input)
				m_input->RemoveEventListener(Rml::EventId::Change, this);
		}

		void ProcessEvent(Rml::Event& _event) override
		{
			std::string value;
			if (auto* input = dynamic_cast<Rml::ElementFormControlInput*>(m_input))
				value = input->GetValue();
			else
				value = _event.GetParameter<Rml::String>("value", "");

			const auto t = lowercase(value);
			if (t == m_text)
				return;
			m_text = t;
			m_onText(t);
		}

	private:
		Rml::Element* m_input;
		std::function<void(const std::string&)> m_onText;
		std::string m_text;
	};

	namespace
	{
		Rml::Element* find(Rml::Element* _root, const std::string& _id)
		{
			if (!_root)
				return nullptr;
			if (_root->GetId() == _id)
				return _root;
			return rml::helper::findChild(_root, _id);
		}
	}

	PatchManagerUiRml::PatchManagerUiRml(pluginLib::patchManager::PatchManager& _db, Host& _host, Rml::Element* _root, DataModel& _dataModel, const Config& _config)
		: m_db(_db)
		, m_host(_host)
		, m_dataModel(_dataModel)
		, m_root(_root)
		, m_colorPickerTemplate(_config.colorPickerTemplate)
		, m_treeDS(*this, find(_root, "pm-tree-datasources"), Tree::Kind::DataSources)
		, m_treeTags(*this, find(_root, "pm-tree-tags"), Tree::Kind::Tags)
		, m_status(_dataModel)
		, m_info(_db, _dataModel)
		, m_rootLayoutList(find(_root, "pm-layout-list"))
		, m_rootLayoutGrid(find(_root, "pm-layout-grid"))
	{
		if (auto* e = find(_root, "pm-list"))
			m_list = std::make_unique<ListModel>(*this, e);
		if (auto* e = find(_root, "pm-grid"))
			m_grid = std::make_unique<ListModel>(*this, e);

		m_searchInputs.push_back(std::make_unique<SearchInput>(find(_root, "pm-search-tree-ds"), [this](const std::string& _t) { m_treeDS.setFilter(_t); }));
		m_searchInputs.push_back(std::make_unique<SearchInput>(find(_root, "pm-search-tree-tags"), [this](const std::string& _t) { m_treeTags.setFilter(_t); }));
		m_searchInputs.push_back(std::make_unique<SearchInput>(find(_root, "pm-search-list"), [this](const std::string& _t) { if (m_list) m_list->setFilter(_t); }));
		m_searchInputs.push_back(std::make_unique<SearchInput>(find(_root, "pm-search-grid"), [this](const std::string& _t) { if (m_grid) m_grid->setFilter(_t); }));

		for (const auto group : _config.groupTypes)
			m_treeDS.addGroup(group);

		m_treeTags.addGroup(GroupType::Categories);

		if (const auto groupCategories = m_treeTags.getGroupItem(GroupType::Categories))
		{
			groupCategories->createSubItem({});	// empty tag = Uncategorized
			groupCategories->setOpened(true);
		}

		m_treeTags.addGroup(GroupType::Tags);

		for (const auto& [type, name] : _config.tagGroups)
			createTag(toGroupType(type), name);

		if (getConfigInt("pm_layout", static_cast<int>(LayoutType::List)) == static_cast<int>(LayoutType::Grid))
			setLayout(LayoutType::Grid);
	}

	namespace
	{
		// one picker at a time; never destroyed (a static destructor would run after RmlUi is gone)
		std::unique_ptr<rml::ColorPicker>& colorPickerSlot()
		{
			static auto* slot = new std::unique_ptr<rml::ColorPicker>();
			return *slot;
		}

		void closeColorPicker()
		{
			colorPickerSlot().reset();
		}
	}

	PatchManagerUiRml::~PatchManagerUiRml()
	{
		// menus and delayed calls of this UI must not outlive its document
		rml::Menu::closeAllModal();
		closeColorPicker();
		rml::Delayed::clear();

		m_destroying = true;
		if (m_attached)
			m_db.setUi(nullptr);
		m_rootLayoutGrid = nullptr;
		m_rootLayoutList = nullptr;
		m_treeDS.getElemTree().getTree().clear();
		m_treeTags.getElemTree().getTree().clear();
	}

	void PatchManagerUiRml::attach()
	{
		m_db.setUi(this);
		m_attached = true;

		// the database may have finished loading long ago, show everything it has
		pluginLib::patchDB::Dirty dirty;
		dirty.dataSources = true;
		dirty.patches = true;
		for (auto t = static_cast<int>(pluginLib::patchDB::TagType::Invalid) + 1; t < static_cast<int>(pluginLib::patchDB::TagType::Count); ++t)
			dirty.tags.insert(static_cast<pluginLib::patchDB::TagType>(t));
		processDirty(dirty);

		m_db.setCurrentPart(m_db.getCurrentPart());
	}

	namespace
	{
		std::shared_ptr<rml::Menu> buildMenu(PatchManagerUiRml::Menu&& _entries)
		{
			auto menu = std::make_shared<rml::Menu>();
			for (auto& e : _entries)
			{
				if (e.label.empty())
					menu->addSeparator();
				else if (!e.children.empty())
					menu->addSubMenu(e.label, buildMenu(std::move(e.children)));
				else
					menu->addEntry(e.label, e.enabled, e.checked, std::move(e.action));
			}
			return menu;
		}
	}

	void PatchManagerUiRml::openMenu(Menu&& _menu, const Rml::Event& _event)
	{
		if (_menu.empty())
			return;
		auto menu = buildMenu(std::move(_menu));
		menu->runModal(_event);
	}

	void PatchManagerUiRml::openMenuAt(Menu&& _menu, Rml::Element* _anyElement, const float _x, const float _y)
	{
		auto* document = _anyElement ? _anyElement->GetOwnerDocument() : nullptr;
		if (_menu.empty() || !document)
			return;
		auto menu = buildMenu(std::move(_menu));
		menu->runModal(document, Rml::Vector2f(_x, _y));
	}

	void PatchManagerUiRml::openColorPicker(Rml::Element* _anyElement, const std::string& _templateFile, const pluginLib::patchDB::Color _initial,
		std::function<void(pluginLib::patchDB::Color)> _done)
	{
		if (!_anyElement || colorPickerSlot())
			return;
		// Built on the next tick, outside the event that asked for it (a menu entry's click, which
		// also removes the menu): elements created during that dispatch here never receive their
		// style sheet rules.
		const auto element = _anyElement->GetObserverPtr();
		rml::Delayed::schedule(0.0, [element, _templateFile, _initial, done = std::move(_done)]() mutable
		{
			if (!element || colorPickerSlot())
				return;
			auto* doc = element->GetOwnerDocument();
			const Rml::Colourb initial(static_cast<uint8_t>(_initial >> 16), static_cast<uint8_t>(_initial >> 8),
				static_cast<uint8_t>(_initial), static_cast<uint8_t>(_initial >> 24));
			colorPickerSlot() = rml::ColorPicker::createFromTemplate(_templateFile, doc, [done = std::move(done)](const bool _confirmed, const Rml::Colourb& _c)
			{
				if (_confirmed && done)
					done(static_cast<pluginLib::patchDB::Color>(_c.alpha) << 24 | static_cast<pluginLib::patchDB::Color>(_c.red) << 16 |
						static_cast<pluginLib::patchDB::Color>(_c.green) << 8 | _c.blue);
				// closed on the next tick: it closes from its own button
				rml::Delayed::schedule(0.0, [] { closeColorPicker(); });
			}, initial);
		});
	}

	bool PatchManagerUiRml::overlayActive()
	{
		return rml::Menu::anyModalOpen() || colorPickerSlot() || rml::InplaceEditor::anyOpen();
	}

	void PatchManagerUiRml::openInplaceEditor(Rml::Element* _element, const std::string& _initial, std::function<void(const std::string&)> _done)
	{
		rml::InplaceEditor::open(_element, _initial, std::move(_done));
	}

	void PatchManagerUiRml::tick(const double _now)
	{
		rml::Delayed::tick(_now);
		if (m_list)
			m_list->tick(_now);
		if (m_grid)
			m_grid->tick(_now);

		if (m_scrollTarget)
		{
			if (auto* c = m_scrollTarget->getElement(); c && c->getElement())
			{
				Rml::ScrollIntoViewOptions options;
				options.vertical = Rml::ScrollAlignment::Nearest;
				options.horizontal = Rml::ScrollAlignment::Nearest;
				options.parentage = Rml::ScrollParentage::All;
				c->getElement()->ScrollIntoView(options);
			}
			m_scrollTarget = nullptr;
		}
	}

	void PatchManagerUiRml::scrollIntoViewAfterLayout(rml::TreeNode* _node)
	{
		m_scrollTarget = _node;
	}

	void PatchManagerUiRml::processDirty(const pluginLib::patchDB::Dirty& _dirty)
	{
		m_treeDS.processDirty(_dirty);
		m_treeTags.processDirty(_dirty);

		getListModel().processDirty(_dirty);

		m_status.setScanning(m_db.isScanning());

		m_info.processDirty(_dirty);
	}

	bool PatchManagerUiRml::setSelectedDataSource(const pluginLib::patchDB::DataSourceNodePtr& _ds)
	{
		return m_treeDS.setSelectedDatasource(_ds);
	}

	void PatchManagerUiRml::setSelectedPatch(const pluginLib::patchDB::PatchPtr& _patch)
	{
		m_info.setPatch(_patch);
	}

	void PatchManagerUiRml::setSelectedPatches(const std::set<pluginLib::patchDB::PatchPtr>& _patches)
	{
		getListModel().setSelectedPatches(_patches);
	}

	bool PatchManagerUiRml::setSelectedPatches(const std::set<pluginLib::patchDB::PatchKey>& _patches)
	{
		return getListModel().setSelectedPatches(_patches);
	}

	void PatchManagerUiRml::setCustomSearch(const pluginLib::patchDB::SearchHandle _sh)
	{
		m_treeDS.getElemTree().getTree().clearSelectedNodes();
		m_treeTags.getElemTree().getTree().clearSelectedNodes();
		getListModel().setContent(_sh);
	}

	void PatchManagerUiRml::bringToFront()
	{
		m_host.bringToFront();
	}

	pluginLib::patchDB::SearchHandle PatchManagerUiRml::getSearchHandle(const pluginLib::patchDB::DataSource& _ds, const bool _selectTreeItem)
	{
		const auto item = m_treeDS.getItem(_ds);
		if (!item)
			return pluginLib::patchDB::g_invalidSearchHandle;

		auto* elem = dynamic_cast<DatasourceTreeElem*>(item->getElement());
		if (!elem)
			return pluginLib::patchDB::g_invalidSearchHandle;

		const auto searchHandle = elem->getSearchHandle();

		// select the item and expand its parents
		if (_selectTreeItem)
			m_treeDS.setSelectedDatasource(item->getDatasource());

		return searchHandle;
	}

	bool PatchManagerUiRml::createTag(const GroupType _group, const std::string& _name)
	{
		m_customGroupNames[_group] = _name;
		return m_treeTags.addGroup(_group);
	}

	std::vector<pluginLib::patchDB::PatchPtr> PatchManagerUiRml::getClipboardPatches() const
	{
		return patchesFromClipboardText(m_db, m_host.productName(), m_host.clipboardText());
	}

	std::string PatchManagerUiRml::getGroupName(const GroupType _type) const
	{
		const auto it = m_customGroupNames.find(_type);
		if (it != m_customGroupNames.end())
			return it->second;
		return jucePluginEditorLib::patchManager::toString(_type);
	}

	void PatchManagerUiRml::addSelectedItem(const Tree& _tree, const rml::TreeNodePtr& _node)
	{
		const auto oldCount = m_selectedItems[&_tree].size();
		m_selectedItems[&_tree].insert(_node);
		if (m_selectedItems[&_tree].size() > oldCount)
			onSelectedItemsChanged();
	}

	void PatchManagerUiRml::removeSelectedItem(const Tree& _tree, const rml::TreeNodePtr& _node)
	{
		if (m_destroying)
			return;
		const auto it = m_selectedItems.find(&_tree);
		if (it == m_selectedItems.end() || !it->second.erase(_node))
			return;
		onSelectedItemsChanged();
	}

	void PatchManagerUiRml::setSelectedItem(const Tree& _tree, const rml::TreeNodePtr& _node)
	{
		m_selectedItems[&_tree] = std::set{_node};

		// the data source selection is the parent search of every tag node (spec 3)
		if (&_tree == &m_treeDS)
		{
			if (auto* elem = dynamic_cast<TreeElem*>(_node->getElement()))
				m_treeTags.onParentSearchChanged(elem->getSearchRequest());
		}

		onSelectedItemsChanged();
	}

	void PatchManagerUiRml::onSelectedItemsChanged()
	{
		if (m_destroying)
			return;

		const auto selectedTags = m_selectedItems[&m_treeTags];

		const auto selectItem = [&](const rml::TreeNodePtr& _item)
		{
			auto* elem = dynamic_cast<TreeElem*>(_item->getElement());
			if (elem && elem->getSearchHandle() != pluginLib::patchDB::g_invalidSearchHandle)
			{
				getListModel().setContent(elem->getSearchHandle());
				return true;
			}
			return false;
		};

		if (!selectedTags.empty())
		{
			if (selectedTags.size() == 1)
			{
				if (selectItem(*selectedTags.begin()))
					return;
			}
			else
			{
				// several tags: the first one's search plus all their tags (AND)
				auto* elem = dynamic_cast<TreeElem*>((*selectedTags.begin())->getElement());
				if (elem)
				{
					auto search = elem->getSearchRequest();
					for (const auto& selectedTag : selectedTags)
					{
						if (auto* e = dynamic_cast<TreeElem*>(selectedTag->getElement()))
							search.tags.add(e->getSearchRequest().tags);
					}
					getListModel().setContent(std::move(search));
				}
				return;
			}
		}

		const auto selectedDataSources = m_selectedItems[&m_treeDS];

		if (!selectedDataSources.empty())
			selectItem(*selectedDataSources.begin());
	}

	void PatchManagerUiRml::setLayout(const LayoutType _layout)
	{
		if (m_layout == _layout || !m_grid || !m_list || !m_rootLayoutGrid || !m_rootLayoutList)
			return;

		auto& oldModel = getListModel();
		m_layout = _layout;
		auto& newModel = getListModel();

		if (oldModel.getSearchHandle() != pluginLib::patchDB::g_invalidSearchHandle)
			newModel.setContent(oldModel.getSearchHandle());
		newModel.setSelectedPatches(oldModel.getSelectedPatches());

		if (_layout == LayoutType::Grid)
		{
			m_rootLayoutList->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
			m_rootLayoutGrid->RemoveProperty(Rml::PropertyId::Display);
		}
		else
		{
			m_rootLayoutList->RemoveProperty(Rml::PropertyId::Display);
			m_rootLayoutGrid->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
		}

		setConfigInt("pm_layout", static_cast<int>(_layout));
	}

	ListModel& PatchManagerUiRml::getListModel()
	{
		if (m_layout == LayoutType::Grid && m_grid)
			return *m_grid;
		return *m_list;
	}

	void PatchManagerUiRml::setListStatus(const uint32_t _selected, const uint32_t _total)
	{
		m_status.setListStatus(_selected, _total);
	}

	pluginLib::patchDB::Color PatchManagerUiRml::getPatchColor(const pluginLib::patchDB::PatchPtr& _patch) const
	{
		// a list based on a tag would be all one colour, prefer the other tags then
		pluginLib::patchDB::TypedTags ignoreTags;

		for (const auto& [tree, items] : m_selectedItems)
		{
			for (const auto& item : items)
			{
				if (auto* elem = dynamic_cast<TreeElem*>(item->getElement()))
					ignoreTags.add(elem->getSearchRequest().tags);
			}
		}
		return m_db.getPatchColor(_patch, ignoreTags);
	}

	Rml::Colourb PatchManagerUiRml::toRmlColor(const pluginLib::patchDB::Color _color)
	{
		if (_color == pluginLib::patchDB::g_invalidColor)
			return {0, 0, 0, 0};
		return Rml::Colourb(
			static_cast<Rml::byte>((_color >> 16) & 0xff),
			static_cast<Rml::byte>((_color >> 8) & 0xff),
			static_cast<Rml::byte>(_color & 0xff),
			static_cast<Rml::byte>((_color >> 24) & 0xff));
	}
}
