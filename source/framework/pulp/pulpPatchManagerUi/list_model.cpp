#include "list_model.h"

#include "patch_drag.h"
#include "rml_listener.h"
#include "patchmanager_ui_rml.h"

#include "jucePluginLib/patchmanager/patchmanager.h"
#include "jucePluginLib/patchmanager/state.h"

#include <algorithm>
#include <map>

#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/StringUtilities.h>
#include <RmlUi/Core/SystemInterface.h>

namespace pulpPatchManagerUi
{
	namespace
	{
		// a selection change activates at most once per this many seconds, the last pick waits (spec 4)
		constexpr double g_selectionChangeRateLimit = 0.25;
	}

	ListModel::ListModel(PatchManagerUiRml& _pm, Rml::Element* _listElement) : m_patchManager(_pm), m_list(_listElement)
	{
		m_hideDuplicatesByHash = m_patchManager.getConfigInt("pm_hideDuplicatesByHash", 0) != 0;
		m_hideDuplicatesByName = m_patchManager.getConfigInt("pm_hideDuplicatesByName", 0) != 0;

		auto& list = m_list.getList();
		list.setMultiselect(true);
		m_onSelectionChanged.set(list.evSelectionChanged, [this](rml::List*) { onSelectionChanged(); });

		m_list.setRenderer([this](Rml::Element& _row, rml::ListEntry& _entry) { render(_row, _entry); });
		m_list.setContextMenu([this](const Rml::Event& _event) { openContextMenu(_event); });
		m_list.setDragHooks({
			[this](const size_t _index) { return createDragData(_index); },
			[this](rml::ElemListEntry& _e, const Rml::Event& _ev, const rml::DragSource* _s) { return canDrop(_e, _ev, _s); },
			[this](rml::ElemListEntry&, const Rml::Event&, const std::vector<std::string>&) { return getSourceType() == pluginLib::patchDB::SourceType::LocalStorage; },
			[this](rml::ElemListEntry& _e, const Rml::Event& _ev, const rml::DragSource*, const rml::DragData* _d) { drop(_e, _ev, _d); },
			[this](rml::ElemListEntry& _e, const Rml::Event&, const std::vector<std::string>& _files) { dropFiles(_e, _files); }
		});

		if (auto* e = m_list.getElement())
			e->AddEventListener(Rml::EventId::Keydown, &m_keyListener);
	}

	ListModel::~ListModel()
	{
		if (auto* e = m_list.getElement())
			e->RemoveEventListener(Rml::EventId::Keydown, &m_keyListener);
		cancelSearch();
	}

	pluginLib::patchManager::PatchManager& ListModel::getDB() const
	{
		return m_patchManager.getDB();
	}

	double ListModel::now() const
	{
		auto* si = Rml::GetSystemInterface();
		return si ? si->GetElapsedTime() : 0.0;
	}

	pluginLib::patchDB::SearchHandle ListModel::getSearchHandle() const
	{
		return m_search ? m_search->handle : pluginLib::patchDB::g_invalidSearchHandle;
	}

	std::set<ListModel::Patch> ListModel::getSelectedPatches() const
	{
		std::set<Patch> result;
		const auto& patches = getPatches();
		for (const auto i : getSelectedEntries())
			if (i < patches.size())
				result.insert(patches[i]);
		return result;
	}

	std::set<ListModel::PatchKey> ListModel::getSelectedPatchKeys() const
	{
		std::set<PatchKey> result;
		for (const auto& p : getSelectedPatches())
			result.insert(PatchKey(*p));
		return result;
	}

	bool ListModel::setSelectedPatches(const std::set<Patch>& _selection)
	{
		if (_selection.empty())
		{
			m_list.getList().deselectAll();
			return false;
		}
		std::set<PatchKey> keys;
		for (const auto& p : _selection)
			keys.insert(PatchKey(*p));
		return setSelectedPatches(keys);
	}

	bool ListModel::setSelectedPatches(const std::set<PatchKey>& _selection)
	{
		if (_selection.empty())
		{
			m_list.getList().deselectAll();
			return false;
		}

		const auto& patches = getPatches();
		std::vector<size_t> indices;
		for (size_t i = 0; i < patches.size(); ++i)
		{
			if (_selection.find(PatchKey(*patches[i])) != _selection.end())
				indices.push_back(i);
		}
		setSelectedEntries(indices);
		return !indices.empty();
	}

	std::vector<size_t> ListModel::getSelectedEntries() const
	{
		return const_cast<rml::ElemList&>(m_list).getList().getSelectedIndices();
	}

	void ListModel::setSelectedEntries(const std::vector<size_t>& _indices)
	{
		// programmatic selection never activates (spec 4)
		m_activateOnSelectionChange = false;
		m_list.getList().setSelectedIndices(_indices);
		m_activateOnSelectionChange = true;
	}

	void ListModel::setContent(const pluginLib::patchDB::SearchHandle _searchHandle)
	{
		cancelSearch();
		if (const auto search = getDB().getSearch(_searchHandle))
			setContent(search);
	}

	void ListModel::setContent(const std::shared_ptr<pluginLib::patchDB::Search>& _search)
	{
		auto selectedPatches = getSelectedPatchKeys();

		m_search = _search;

		m_patches.clear();
		{
			std::shared_lock lock(_search->resultsMutex);
			m_patches.insert(m_patches.end(), _search->results.begin(), _search->results.end());
		}

		sortPatches();
		filterPatches();
		updateEntries();

		// without a selection, the patch the current part has is selected
		if (selectedPatches.empty())
			selectedPatches.insert(getDB().getState().getPatch(getDB().getCurrentPart()));

		if (setSelectedPatches(selectedPatches))
		{
			m_list.scrollIntoView(getSelectedEntries().front());
		}
		else if (auto* e = m_list.getElement())
		{
			e->SetScrollTop(0);
			e->SetScrollLeft(0);
		}

		m_patchManager.setListStatus(static_cast<uint32_t>(getSelectedEntries().size()), static_cast<uint32_t>(getPatches().size()));
	}

	void ListModel::setContent(pluginLib::patchDB::SearchRequest&& _search)
	{
		cancelSearch();
		const auto sh = getDB().search(std::move(_search));
		setContent(sh);
		m_searchHandle = sh;
	}

	void ListModel::cancelSearch()
	{
		if (m_searchHandle == pluginLib::patchDB::g_invalidSearchHandle)
			return;
		getDB().cancelSearch(m_searchHandle);
		m_searchHandle = pluginLib::patchDB::g_invalidSearchHandle;
	}

	ListModel::Patch ListModel::getPatch(const size_t _index) const
	{
		const auto& patches = getPatches();
		return _index < patches.size() ? patches[_index] : Patch{};
	}

	void ListModel::filterPatches()
	{
		if (m_filter.empty() && !m_hideDuplicatesByHash && !m_hideDuplicatesByName)
		{
			m_filteredPatches.clear();
			return;
		}

		m_filteredPatches.clear();
		m_filteredPatches.reserve(m_patches.size());

		std::set<pluginLib::patchDB::PatchHash> knownHashes;
		std::set<std::string> knownNames;

		for (const auto& patch : m_patches)
		{
			if (m_hideDuplicatesByHash && !knownHashes.insert(patch->hash).second)
				continue;
			if (m_hideDuplicatesByName && !knownNames.insert(patch->getName()).second)
				continue;
			if (m_filter.empty() || match(patch))
				m_filteredPatches.push_back(patch);
		}
	}

	void ListModel::sortPatches()
	{
		pluginLib::patchManager::sortPatches(m_patches, getSourceType());
	}

	bool ListModel::match(const Patch& _patch) const
	{
		return lowercase(_patch->getName()).find(m_filter) != std::string::npos;
	}

	pluginLib::patchDB::DataSourceNodePtr ListModel::getDatasource() const
	{
		return m_search ? m_search->request.sourceNode : nullptr;
	}

	pluginLib::patchDB::SourceType ListModel::getSourceType() const
	{
		return m_search ? m_search->getSourceType() : pluginLib::patchDB::SourceType::Invalid;
	}

	void ListModel::processDirty(const pluginLib::patchDB::Dirty& _dirty)
	{
		if (!m_search || _dirty.searches.empty())
			return;
		if (_dirty.searches.find(m_search->handle) != _dirty.searches.end())
			setContent(m_search);
	}

	void ListModel::activateSelectedPatch()
	{
		const auto patches = getSelectedPatches();
		if (patches.size() != 1 || !m_search)
			return;

		const auto t = now();
		const auto elapsed = t - m_lastActivationTime;

		if (elapsed >= g_selectionChangeRateLimit)
		{
			m_activatePatch = {};
			getDB().setSelectedPatch(*patches.begin(), m_search->handle);
			m_lastActivationTime = t;
		}
		else
		{
			m_activatePatch = *patches.begin();
			m_activateSearchHandle = m_search->handle;
			m_activateAt = m_lastActivationTime + g_selectionChangeRateLimit;
		}
	}

	void ListModel::tick(const double _now)
	{
		m_list.update();

		if (!m_activatePatch || _now < m_activateAt)
			return;

		const auto patch = m_activatePatch;
		m_activatePatch = {};
		getDB().setSelectedPatch(patch, m_activateSearchHandle);
		m_lastActivationTime = _now;
		m_activateSearchHandle = pluginLib::patchDB::g_invalidSearchHandle;
	}

	void ListModel::updateEntries()
	{
		const auto& patches = getPatches();
		auto& list = m_list.getList();

		std::vector<rml::List::EntryPtr> entries;
		entries.reserve(patches.size());
		for (const auto& p : patches)
			entries.push_back(std::make_shared<ListItem>(list, p));
		list.setEntries(std::move(entries));
	}

	void ListModel::render(Rml::Element& _row, rml::ListEntry& _entry) const
	{
		rml::touchDom();
		const auto* item = dynamic_cast<ListItem*>(&_entry);
		if (!item || !item->getPatch())
			return;

		const auto& patch = item->getPatch();

		if (auto* name = rml::helper::findChild(&_row, "name"))
			name->SetInnerRML(Rml::StringUtilities::EncodeRml(patch->getName()));

		if (auto* color = rml::helper::findChild(&_row, "color"))
		{
			const auto c = m_patchManager.getPatchColor(patch);
			if (c == pluginLib::patchDB::g_invalidColor)
			{
				color->SetProperty(Rml::PropertyId::Visibility, Rml::Property(Rml::Style::Visibility::Hidden));
			}
			else
			{
				const auto rc = PatchManagerUiRml::toRmlColor(c);
				color->SetProperty(Rml::PropertyId::Color, Rml::Property(rc, Rml::Unit::COLOUR));
				color->SetProperty(Rml::PropertyId::ImageColor, Rml::Property(rc, Rml::Unit::COLOUR));
				color->SetProperty(Rml::PropertyId::Visibility, Rml::Property(Rml::Style::Visibility::Visible));
			}
		}
	}

	void ListModel::setFilter(const std::string& _filter)
	{
		setFilter(_filter, m_hideDuplicatesByHash, m_hideDuplicatesByName);
	}

	void ListModel::setHideDuplicates(const bool _byHash, const bool _byName)
	{
		setFilter(m_filter, _byHash, _byName);
	}

	void ListModel::setFilter(const std::string& _filter, const bool _hideDuplicatesByHash, const bool _hideDuplicatesByName)
	{
		if (m_filter == _filter && _hideDuplicatesByHash == m_hideDuplicatesByHash && _hideDuplicatesByName == m_hideDuplicatesByName)
			return;

		const auto selected = getSelectedPatches();

		m_filter = _filter;

		if (m_hideDuplicatesByHash != _hideDuplicatesByHash)
		{
			m_hideDuplicatesByHash = _hideDuplicatesByHash;
			m_patchManager.setConfigInt("pm_hideDuplicatesByHash", m_hideDuplicatesByHash ? 1 : 0);
		}
		if (m_hideDuplicatesByName != _hideDuplicatesByName)
		{
			m_hideDuplicatesByName = _hideDuplicatesByName;
			m_patchManager.setConfigInt("pm_hideDuplicatesByName", m_hideDuplicatesByName ? 1 : 0);
		}

		filterPatches();
		updateEntries();
		setSelectedPatches(selected);

		m_patchManager.setListStatus(static_cast<uint32_t>(selected.size()), static_cast<uint32_t>(getPatches().size()));
	}

	void ListModel::onSelectionChanged()
	{
		if (m_activateOnSelectionChange)
			activateSelectedPatch();

		m_patchManager.setListStatus(static_cast<uint32_t>(getSelectedPatches().size()), static_cast<uint32_t>(getPatches().size()));
	}

	void ListModel::onListKeyDown(Rml::Event& _event)
	{
		if (rml::helper::getKeyIdentifier(_event) != Rml::Input::KI_F2)
			return;

		const auto selected = getSelectedEntries();
		if (selected.size() != 1)
			return;

		const auto entry = m_list.getList().getEntry(selected.front());
		if (!entry || !entry->getElement())
			return;

		const auto patch = getPatch(selected.front());

		m_patchManager.editInPlace(entry->getElement()->getElement(), patch->getName(), [this, patch](const std::string& _newName)
		{
			getDB().renamePatch(patch, _newName);
			if (m_search)
				setContent(m_search);
		});

		_event.StopPropagation();
	}

	void ListModel::openContextMenu(const Rml::Event& _event)
	{
		const auto selectedPatches = getSelectedPatches();
		const auto hasSelectedPatches = !selectedPatches.empty();

		PatchManagerUiRml::Menu menu;

		if (hasSelectedPatches)
			menu.push_back(m_patchManager.exportMenu("Export selected...", {selectedPatches.begin(), selectedPatches.end()}));
		menu.push_back(m_patchManager.exportMenu("Export all...", getPatches()));

		if (hasSelectedPatches)
		{
			bool haveSeparator = false;
			const auto tryAddSeparator = [&]
			{
				if (!haveSeparator)
					menu.push_back({});
				haveSeparator = true;
			};

			pluginLib::patchDB::TypedTags tags;
			for (const auto& p : selectedPatches)
				tags.add(p->getTags());

			if (selectedPatches.size() == 1)
			{
				tryAddSeparator();
				const auto patch = *selectedPatches.begin();

				const auto entry = m_list.getList().getEntry(getSelectedEntries().front());
				if (entry && entry->getElement())
				{
					auto* elem = entry->getElement()->getElement();
					menu.push_back({"Rename...", [this, patch, elem]
					{
						m_patchManager.editInPlace(elem, patch->getName(), [this, patch](const std::string& _newName)
						{
							getDB().renamePatch(patch, _newName);
							if (m_search)
								setContent(m_search);
						});
					}});
				}

				menu.push_back({"Locate", [this, patch]
				{
					m_patchManager.setSelectedDataSource(patch->source.lock());
				}});
			}

			if (m_search && !m_search->request.tags.empty())
			{
				tryAddSeparator();
				menu.push_back({"Remove selected", [this, s = selectedPatches]
				{
					const std::vector<Patch> patches(s.begin(), s.end());
					pluginLib::patchDB::TypedTags removeTags;
					for (const auto& [type, t] : m_search->request.tags.get())
						for (const auto& tag : t.getAdded())
							removeTags.addRemoved(type, tag);
					getDB().modifyTags(patches, removeTags);
				}});
			}
			else if (getSourceType() == pluginLib::patchDB::SourceType::LocalStorage)
			{
				tryAddSeparator();
				menu.push_back({"Delete selected", [this, s = selectedPatches]
				{
					m_patchManager.confirm("Confirmation needed", "Delete selected patches from bank?", [this, s]
					{
						const std::vector<Patch> patches(s.begin(), s.end());
						if (m_search)
							getDB().removePatches(m_search->request.sourceNode, patches);
					});
				}});
			}

			if (tags.containsAdded())
			{
				bool sep = false;
				for (const auto& [type, t] : tags.get())
				{
					if (t.empty())
						continue;
					const auto typeName = getDB().getTagTypeName(type);
					if (typeName.empty())
						continue;

					PatchManagerUiRml::MenuEntry sub;
					sub.label = "Remove from " + typeName;
					for (const auto& tag : t.getAdded())
					{
						pluginLib::patchDB::TypedTags removeTags;
						removeTags.addRemoved(type, tag);
						std::vector<Patch> patches(selectedPatches.begin(), selectedPatches.end());
						sub.children.push_back({tag, [this, s = std::move(patches), removeTags] { getDB().modifyTags(s, removeTags); }});
					}
					if (!sep)
						menu.push_back({});
					sep = true;
					menu.push_back(std::move(sub));
				}
			}

			{
				bool sep = false;
				for (uint32_t i = 0; i < static_cast<uint32_t>(pluginLib::patchDB::TagType::Count); ++i)
				{
					const auto type = static_cast<pluginLib::patchDB::TagType>(i);
					std::set<pluginLib::patchDB::Tag> availTags;
					getDB().getTags(type, availTags);
					if (availTags.empty())
						continue;
					const auto typeName = getDB().getTagTypeName(type);
					if (typeName.empty())
						continue;

					PatchManagerUiRml::MenuEntry sub;
					sub.label = "Add to " + typeName;
					for (const auto& tag : availTags)
					{
						pluginLib::patchDB::TypedTags addTags;
						addTags.add(type, tag);
						std::vector<Patch> patches(selectedPatches.begin(), selectedPatches.end());
						sub.children.push_back({tag, [this, addTags, s = std::move(patches)] { getDB().modifyTags(s, addTags); }});
					}
					if (!sep)
						menu.push_back({});
					sep = true;
					menu.push_back(std::move(sub));
				}
			}
		}

		menu.push_back({});
		{
			PatchManagerUiRml::MenuEntry e{"Hide duplicates (by hash)", [this] { setFilter(m_filter, !m_hideDuplicatesByHash, m_hideDuplicatesByName); }};
			e.checked = m_hideDuplicatesByHash;
			menu.push_back(std::move(e));
		}
		{
			PatchManagerUiRml::MenuEntry e{"Hide duplicates (by name)", [this] { setFilter(m_filter, m_hideDuplicatesByHash, !m_hideDuplicatesByName); }};
			e.checked = m_hideDuplicatesByName;
			menu.push_back(std::move(e));
		}

		menu.push_back({});
		{
			PatchManagerUiRml::MenuEntry layout;
			layout.label = "Layout";
			PatchManagerUiRml::MenuEntry list{"List + Info", [this] { m_patchManager.setLayout(PatchManagerUiRml::LayoutType::List); }};
			list.checked = m_patchManager.getLayout() == PatchManagerUiRml::LayoutType::List;
			PatchManagerUiRml::MenuEntry grid{"Grid", [this] { m_patchManager.setLayout(PatchManagerUiRml::LayoutType::Grid); }};
			grid.checked = m_patchManager.getLayout() == PatchManagerUiRml::LayoutType::Grid;
			layout.children.push_back(std::move(list));
			layout.children.push_back(std::move(grid));
			menu.push_back(std::move(layout));
		}

		m_patchManager.showMenu(std::move(menu), _event);
	}

	std::unique_ptr<rml::DragData> ListModel::createDragData(const size_t _index)
	{
		auto indices = getSelectedEntries();
		if (std::find(indices.begin(), indices.end(), _index) == indices.end())
			indices = {_index};

		std::map<uint32_t, Patch> patches;
		for (const auto i : indices)
		{
			if (auto patch = getPatch(i))
				patches.insert({static_cast<uint32_t>(i), std::move(patch)});
		}
		if (patches.empty())
			return {};
		return std::make_unique<PatchDragData>(m_patchManager, std::move(patches));
	}

	bool ListModel::canDrop(rml::ElemListEntry& _entry, const Rml::Event& _event, const rml::DragSource* _source)
	{
		if (getSourceType() != pluginLib::patchDB::SourceType::LocalStorage)
			return false;

		if (dynamic_cast<const rml::ElemListEntry*>(_source))
		{
			// reordering the list itself, which a filter would make ambiguous
			if (hasFilters())
				return false;
			_entry.setAllowLocations(false, true);
			return true;
		}

		if (PatchDragData::patchesOf(_source).empty())
			return _entry.rml::DragTarget::canDrop(_event, _source);

		// other patches replace a row, they are not placed between rows
		_entry.setAllowLocations(false, false);
		return true;
	}

	void ListModel::drop(rml::ElemListEntry& _entry, const Rml::Event& _event, const rml::DragData* _data)
	{
		const auto* data = PatchDragData::fromData(_data);
		if (!data)
			return;
		const auto patches = data->getPatchList();
		if (patches.empty())
			return;

		auto index = _entry.getIndex();
		if (_entry.getDragLocationV() == rml::DragTarget::Location::Bottom)
			++index;

		if (dynamic_cast<rml::ElemListEntry*>(rml::DragSource::fromElement(rml::DragSource::dragElement(_event))))
		{
			getDB().movePatchesTo(static_cast<uint32_t>(index), patches);
			setContent(getSearchHandle());
		}

		if (patches.size() != 1 || !data->isPartValid())
			return;

		if (_entry.getDragLocationV() == rml::DragTarget::Location::Center)
		{
			if (const auto existing = getPatch(index))
			{
				const auto part = data->getPart();
				m_patchManager.confirm("Replace Patch",
					"Do you want to replace the existing patch '" + existing->name + "' with contents of part " + std::to_string(part + 1) + "?",
					[db = &getDB(), existing, replacement = patches.front()]
					{
						db->replacePatch(existing, replacement);
					});
				return;
			}
		}

		const auto source = getDatasource();
		if (!source)
			return;

		const auto part = data->getPart();
		getDB().copyPatchesTo(source, patches, static_cast<int>(index), [db = &getDB(), part](const std::vector<pluginLib::patchDB::PatchPtr>& _saved)
		{
			if (_saved.empty())
				return;
			// the copy completes on the loader thread; select it on the UI thread
			rml::Delayed::post([db, part, patch = _saved.front()]
			{
				db->setSelectedPatch(static_cast<uint32_t>(part), patch);
			});
		});
	}

	void ListModel::dropFiles(rml::ElemListEntry& _entry, const std::vector<std::string>& _files)
	{
		if (getSourceType() != pluginLib::patchDB::SourceType::LocalStorage)
			return;

		const auto patches = getDB().loadPatchesFromFiles(_files);
		if (patches.empty())
			return;

		const auto ds = getDatasource();
		if (!ds)
			return;

		auto index = _entry.getIndex();
		if (_entry.getDragLocationV() == rml::DragTarget::Location::Bottom)
			++index;

		getDB().copyPatchesTo(ds, patches, static_cast<int>(index));
	}
}
