#pragma once

// Selection model of a list. Mirrors juceRmlUi::List / juceRmlUi::ListEntry.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "baseLib/event.h"

#include <RmlUi/Core/Input.h>

namespace pulpPatchManagerUi::rml
{
	class List;
	class ElemListEntry;

	class ListEntry
	{
		friend class List;
	public:
		static constexpr size_t InvalidIndex = static_cast<size_t>(-1);

		baseLib::Event<ListEntry*, bool> evSelected;

		explicit ListEntry(List& _list) : m_list(_list) {}
		virtual ~ListEntry() = default;

		ListEntry(const ListEntry&) = delete;
		ListEntry& operator = (const ListEntry&) = delete;

		bool isSelected() const { return m_selected; }
		size_t getIndex() const { return m_index; }
		List& getList() const { return m_list; }

		void setElement(ElemListEntry* _elem) { m_element = _elem; }
		ElemListEntry* getElement() const { return m_element; }

	private:
		bool setSelected(bool _selected);

		List& m_list;
		size_t m_index = InvalidIndex;
		bool m_selected = false;
		ElemListEntry* m_element = nullptr;
	};

	class List
	{
	public:
		static constexpr size_t InvalidIndex = static_cast<size_t>(-1);
		using EntryPtr = std::shared_ptr<ListEntry>;

		baseLib::Event<List*> evEntriesChanged;
		baseLib::Event<List*> evSelectionChanged;

		bool empty() const { return m_entries.empty(); }
		size_t size() const { return m_entries.size(); }

		void setEntries(std::vector<EntryPtr>&& _entries);
		EntryPtr getEntry(size_t _index) const;

		bool setSelected(size_t _index, bool _selected, bool _allowMultiselect = true, bool _notify = true);

		std::vector<size_t> getSelectedIndices() const;
		std::vector<EntryPtr> getSelectedEntries() const;

		bool getMultiselect() const { return m_allowMultiselect; }
		void setMultiselect(const bool _enabled) { m_allowMultiselect = _enabled; }

		size_t handleNavigationKey(Rml::Input::KeyIdentifier _key, bool _ctrl, bool _shift, uint32_t _gridItemsPerColumn);
		bool selectRangeViaShiftKey(size_t _index);
		bool setSelectedIndices(const std::vector<size_t>& _indices, bool _notify = true);
		bool deselectAll(bool _notify = true);

	private:
		std::vector<EntryPtr> m_entries;
		bool m_allowMultiselect = false;
	};
}
