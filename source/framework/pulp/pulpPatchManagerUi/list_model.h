#pragma once

// The patch list: the results of one live search, sorted as the patch manager
// sorts them, text and duplicate filters, selection and activation. Mirrors
// patchManagerRml::ListModel and ListItem.

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "jucePluginLib/patchdb/patch.h"
#include "jucePluginLib/patchdb/patchdbtypes.h"
#include "jucePluginLib/patchdb/search.h"

#include "rml_elem_list.h"

namespace pluginLib::patchManager
{
	class PatchManager;
}

namespace pulpPatchManagerUi
{
	class PatchManagerUiRml;

	class ListItem final : public rml::ListEntry
	{
	public:
		ListItem(rml::List& _list, pluginLib::patchDB::PatchPtr _patch) : ListEntry(_list), m_patch(std::move(_patch)) {}
		const pluginLib::patchDB::PatchPtr& getPatch() const { return m_patch; }
	private:
		pluginLib::patchDB::PatchPtr m_patch;
	};

	class ListModel
	{
	public:
		using Patch = pluginLib::patchDB::PatchPtr;
		using PatchKey = pluginLib::patchDB::PatchKey;
		using Patches = std::vector<Patch>;

		ListModel(PatchManagerUiRml& _pm, Rml::Element* _listElement);
		~ListModel();

		PatchManagerUiRml& getPatchManager() const { return m_patchManager; }
		pluginLib::patchManager::PatchManager& getDB() const;

		rml::ElemList& getElemList() { return m_list; }

		pluginLib::patchDB::SearchHandle getSearchHandle() const;
		std::set<Patch> getSelectedPatches() const;
		std::set<PatchKey> getSelectedPatchKeys() const;
		bool setSelectedPatches(const std::set<Patch>& _selection);
		bool setSelectedPatches(const std::set<PatchKey>& _selection);

		std::vector<size_t> getSelectedEntries() const;
		void setSelectedEntries(const std::vector<size_t>& _indices);

		void setContent(pluginLib::patchDB::SearchHandle _searchHandle);
		void setContent(pluginLib::patchDB::SearchRequest&& _search);
		void setContent(const std::shared_ptr<pluginLib::patchDB::Search>& _search);

		void cancelSearch();

		const Patches& getPatches() const
		{
			if (m_filter.empty() && !m_hideDuplicatesByHash && !m_hideDuplicatesByName)
				return m_patches;
			return m_filteredPatches;
		}

		Patch getPatch(size_t _index) const;

		void filterPatches();
		void sortPatches();
		bool match(const Patch& _patch) const;

		pluginLib::patchDB::DataSourceNodePtr getDatasource() const;
		pluginLib::patchDB::SourceType getSourceType() const;

		void processDirty(const pluginLib::patchDB::Dirty& _dirty);

		void activateSelectedPatch();
		void tick(double _now);	// delayed activation of a rate-limited selection

		void setFilter(const std::string& _filter);
		void setHideDuplicates(bool _byHash, bool _byName);
		bool getHideDuplicatesByHash() const { return m_hideDuplicatesByHash; }
		bool getHideDuplicatesByName() const { return m_hideDuplicatesByName; }
		bool hasFilters() const { return !m_filter.empty() || m_hideDuplicatesByHash || m_hideDuplicatesByName; }

		void openContextMenu(const Rml::Event& _event);

		// drag and drop of rows. A row drags the selection if it is selected, else itself. A user bank's rows
		// take: rows of the same list (reordering, top or bottom half, not while a filter is on), other patches
		// (the row as a whole; a part's patch replaces it after a question or is inserted), and files (copied
		// in at the row)
		std::unique_ptr<rml::DragData> createDragData(size_t _index);
		bool canDrop(rml::ElemListEntry& _entry, const Rml::Event& _event, const rml::DragSource* _source);
		void drop(rml::ElemListEntry& _entry, const Rml::Event& _event, const rml::DragData* _data);
		void dropFiles(rml::ElemListEntry& _entry, const std::vector<std::string>& _files);

	private:
		void updateEntries();
		void setFilter(const std::string& _filter, bool _hideDuplicatesByHash, bool _hideDuplicatesByName);
		void onSelectionChanged();
		void onListKeyDown(Rml::Event& _event);
		void render(Rml::Element& _row, rml::ListEntry& _entry) const;
		double now() const;

		class KeyListener final : public Rml::EventListener
		{
		public:
			explicit KeyListener(ListModel& _m) : m_model(_m) {}
			void ProcessEvent(Rml::Event& _event) override { m_model.onListKeyDown(_event); }
		private:
			ListModel& m_model;
		};

		PatchManagerUiRml& m_patchManager;
		rml::ElemList m_list;
		KeyListener m_keyListener{*this};

		std::shared_ptr<pluginLib::patchDB::Search> m_search;
		Patches m_patches;
		Patches m_filteredPatches;
		std::string m_filter;
		bool m_hideDuplicatesByHash = false;
		bool m_hideDuplicatesByName = false;
		pluginLib::patchDB::SearchHandle m_searchHandle = pluginLib::patchDB::g_invalidSearchHandle;
		bool m_activateOnSelectionChange = true;

		double m_lastActivationTime = -1000.0;
		Patch m_activatePatch;
		pluginLib::patchDB::SearchHandle m_activateSearchHandle = pluginLib::patchDB::g_invalidSearchHandle;
		double m_activateAt = 0.0;

		baseLib::EventListener<rml::List*> m_onSelectionChanged;
	};
}
