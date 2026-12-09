#include "rml_list.h"

#include <set>

namespace pulpPatchManagerUi::rml
{
	bool ListEntry::setSelected(const bool _selected)
	{
		if (m_selected == _selected)
			return false;
		m_selected = _selected;
		evSelected(this, _selected);
		return true;
	}

	void List::setEntries(std::vector<EntryPtr>&& _entries)
	{
		for (auto& e : m_entries)
			e->m_index = InvalidIndex;
		m_entries = std::move(_entries);
		for (size_t i = 0; i < m_entries.size(); ++i)
			m_entries[i]->m_index = i;
		evEntriesChanged(this);
	}

	List::EntryPtr List::getEntry(const size_t _index) const
	{
		return _index < m_entries.size() ? m_entries[_index] : nullptr;
	}

	bool List::setSelected(const size_t _index, const bool _selected, const bool _allowMultiselect, const bool _notify)
	{
		if (_index >= m_entries.size())
			return false;

		bool changed = false;

		if (_selected && !(_allowMultiselect && m_allowMultiselect))
		{
			for (auto& entry : m_entries)
				changed |= entry->setSelected(entry->getIndex() == _index);
		}
		else
		{
			changed = m_entries[_index]->setSelected(_selected);
		}

		if (changed && _notify)
			evSelectionChanged(this);
		return changed;
	}

	size_t List::handleNavigationKey(const Rml::Input::KeyIdentifier _key, const bool _ctrl, const bool _shift, const uint32_t _gridItemsPerColumn)
	{
		using namespace Rml::Input;

		const auto entries = getSelectedEntries();
		if (entries.empty())
			return InvalidIndex;

		switch (_key)
		{
		case KI_UP:
			{
				const auto i = entries.front()->getIndex();
				if (i == 0)
					return InvalidIndex;
				setSelected(i - 1, true, _ctrl || _shift);
				return i - 1;
			}
		case KI_DOWN:
			{
				const auto i = entries.back()->getIndex();
				if (i + 1 >= size())
					return InvalidIndex;
				setSelected(i + 1, true, _ctrl || _shift);
				return i + 1;
			}
		case KI_LEFT:
			if (_gridItemsPerColumn > 1)
			{
				const auto i = entries.front()->getIndex();
				if (i < _gridItemsPerColumn)
					return InvalidIndex;
				const auto n = i - _gridItemsPerColumn;
				if (_shift)
					selectRangeViaShiftKey(n);
				else
					setSelected(n, true, false);
				return n;
			}
			return InvalidIndex;
		case KI_RIGHT:
			if (_gridItemsPerColumn > 1)
			{
				const auto n = entries.back()->getIndex() + _gridItemsPerColumn;
				if (n >= size())
					return InvalidIndex;
				if (_shift)
					selectRangeViaShiftKey(n);
				else
					setSelected(n, true, false);
				return n;
			}
			return InvalidIndex;
		default:
			return InvalidIndex;
		}
	}

	bool List::selectRangeViaShiftKey(const size_t _index)
	{
		const auto selected = getSelectedEntries();
		if (selected.empty())
			return false;

		const auto first = selected.front()->getIndex();
		const auto last = selected.back()->getIndex();

		bool changed = false;
		if (_index < first)
		{
			for (size_t i = _index; i < first; ++i)
				changed |= setSelected(i, true, true, false);
		}
		else if (_index > last)
		{
			for (size_t i = last + 1; i <= _index; ++i)
				changed |= setSelected(i, true, true, false);
		}
		if (changed)
			evSelectionChanged(this);
		return true;
	}

	bool List::setSelectedIndices(const std::vector<size_t>& _indices, const bool _notify)
	{
		if (_indices.empty())
			return deselectAll(_notify);

		const std::set<size_t> selection(_indices.begin(), _indices.end());

		bool res = false;
		for (auto& entry : m_entries)
			res |= entry->setSelected(selection.count(entry->getIndex()) != 0);

		// one index never notifies, as upstream: it is how the list shows the active patch
		if (res && _notify && _indices.size() > 1)
			evSelectionChanged(this);
		return res;
	}

	bool List::deselectAll(const bool _notify)
	{
		bool res = false;
		for (auto& entry : m_entries)
			res |= entry->setSelected(false);
		if (res && _notify)
			evSelectionChanged(this);
		return res;
	}

	std::vector<size_t> List::getSelectedIndices() const
	{
		std::vector<size_t> result;
		for (const auto& e : m_entries)
			if (e->isSelected())
				result.push_back(e->getIndex());
		return result;
	}

	std::vector<List::EntryPtr> List::getSelectedEntries() const
	{
		std::vector<EntryPtr> result;
		for (const auto& e : m_entries)
			if (e->isSelected())
				result.push_back(e);
		return result;
	}
}
