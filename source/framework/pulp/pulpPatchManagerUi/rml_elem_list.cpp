#include "rml_elem_list.h"

#include "rml_elem_tree.h"	// helper

#include <cmath>
#include <cstdint>

#include <RmlUi/Core/Box.h>
#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/ScrollTypes.h>

namespace pulpPatchManagerUi::rml
{
	// ---------------------------------------------------------------- ElemListEntry

	ElemListEntry::ElemListEntry(ElemList& _list, Rml::ElementPtr&& _element) : m_list(_list), m_owned(std::move(_element))
	{
		m_raw = m_owned.get();
		m_raw->AddEventListener(Rml::EventId::Click, this);
		m_raw->AddEventListener(Rml::EventId::Mousedown, this);
		DragSource::init(m_raw);
		DragTarget::init(m_raw);
	}

	size_t ElemListEntry::getIndex() const
	{
		return m_entry ? m_entry->getIndex() : SIZE_MAX;
	}

	std::unique_ptr<DragData> ElemListEntry::createDragData()
	{
		const auto& hooks = m_list.getDragHooks();
		return hooks.createDragData && m_entry ? hooks.createDragData(getIndex()) : nullptr;
	}

	bool ElemListEntry::canDrop(const Rml::Event& _event, const DragSource* _source)
	{
		const auto& hooks = m_list.getDragHooks();
		return m_entry && hooks.canDrop ? hooks.canDrop(*this, _event, _source) : false;
	}

	bool ElemListEntry::canDropFiles(const Rml::Event& _event, const std::vector<std::string>& _files)
	{
		const auto& hooks = m_list.getDragHooks();
		return m_entry && hooks.canDropFiles ? hooks.canDropFiles(*this, _event, _files) : false;
	}

	void ElemListEntry::drop(const Rml::Event& _event, const DragSource* _source, const DragData* _data)
	{
		if (const auto& hooks = m_list.getDragHooks(); m_entry && hooks.drop)
			hooks.drop(*this, _event, _source, _data);
	}

	void ElemListEntry::dropFiles(const Rml::Event& _event, const FileDragData*, const std::vector<std::string>& _files)
	{
		if (const auto& hooks = m_list.getDragHooks(); m_entry && hooks.dropFiles)
			hooks.dropFiles(*this, _event, _files);
	}

	ElemListEntry::~ElemListEntry()
	{
		DragSource::release();
		DragTarget::release();
		m_raw->RemoveEventListener(Rml::EventId::Click, this);
		m_raw->RemoveEventListener(Rml::EventId::Mousedown, this);
		setListItem({});
	}

	void ElemListEntry::setListItem(const List::EntryPtr& _entry)
	{
		if (m_entry == _entry)
			return;

		if (m_entry && m_entry->getElement() == this)
			m_entry->setElement(nullptr);

		m_onSelected.reset();
		m_entry = _entry;

		if (m_entry)
		{
			m_entry->setElement(this);
			m_onSelected.set(m_entry->evSelected, [this](ListEntry*, bool) { updateState(); });
		}
		updateState();
	}

	void ElemListEntry::updateState()
	{
		touchDom();
		m_raw->SetPseudoClass("selected", m_entry && m_entry->isSelected());
	}

	void ElemListEntry::ProcessEvent(Rml::Event& _event)
	{
		if (!m_entry || _event.GetCurrentElement() != m_raw)
			return;

		if (_event.GetId() == Rml::EventId::Click)
			m_list.onEntryClicked(*this, _event);
		else if (helper::isContextMenu(_event))
			m_list.onEntryContextMenu(*this, _event);
	}

	// ---------------------------------------------------------------- ElemList

	ElemList::ElemList(Rml::Element* _listElement) : m_element(_listElement)
	{
		for (int i = 0; m_element && i < m_element->GetNumChildren(); ++i)
		{
			auto* c = m_element->GetChild(i);
			if (c->GetTagName() == "listentry")
			{
				m_template = c;
				break;
			}
		}

		if (!m_element)
			return;

		m_element->SetAttribute("data-pm", "1");

		// rows the product rendered into this list before are not ours
		for (int i = m_element->GetNumChildren() - 1; i >= 0; --i)
		{
			auto* c = m_element->GetChild(i);
			if (c != m_template && c->GetTagName() == "listentry")
				m_element->RemoveChild(c);
		}

		if (m_template)
		{
			m_template->SetAttribute("data-pm", "template");
			m_template->RemoveAttribute("data-pulp-template");
		}

		m_spacerTL = createSpacer();
		m_spacerBR = createSpacer();

		{
			auto dummy = m_element->GetOwnerDocument()->CreateElement("div");
			dummy->SetAttribute("data-pm", "scroll-dummy");
			dummy->SetProperty(Rml::PropertyId::Position, Rml::Property(Rml::Style::Position::Absolute));
			dummy->SetProperty(Rml::PropertyId::Top, Rml::Property(1.0f, Rml::Unit::PX));
			dummy->SetProperty(Rml::PropertyId::Left, Rml::Property(1.0f, Rml::Unit::PX));
			dummy->SetProperty(Rml::PropertyId::Width, Rml::Property(1.0f, Rml::Unit::PX));
			dummy->SetProperty(Rml::PropertyId::Height, Rml::Property(1.0f, Rml::Unit::PX));
			dummy->SetProperty(Rml::PropertyId::Visibility, Rml::Property(Rml::Style::Visibility::Hidden));
			m_scrollDummy = m_element->AppendChild(std::move(dummy));
		}

		m_element->AddEventListener(Rml::EventId::Scroll, this);
		m_element->AddEventListener(Rml::EventId::Keydown, this);
		m_element->AddEventListener(Rml::EventId::Mousescroll, this);

		m_onEntriesChanged.set(m_list.evEntriesChanged, [this](List*)
		{
			if (getLayoutType() == LayoutType::Grid)
				releaseGrid();
			else
				updateActiveEntries(1, 0, true);
			m_dirty = true;
		});
	}

	ElemList::~ElemList()
	{
		if (m_element)
		{
			m_element->RemoveEventListener(Rml::EventId::Scroll, this);
			m_element->RemoveEventListener(Rml::EventId::Keydown, this);
			m_element->RemoveEventListener(Rml::EventId::Mousescroll, this);
		}
		if (getLayoutType() == LayoutType::Grid)
			releaseGrid();
		for (auto& [i, e] : m_active)
		{
			if (auto* p = e->getElement()->GetParentNode())
				e->giveElement(p->RemoveChild(e->getElement()));
		}
		m_active.clear();
		m_pool.clear();
	}

	Rml::Element* ElemList::createSpacer()
	{
		auto spacer = m_element->GetOwnerDocument()->CreateElement("div");
		spacer->SetProperty(Rml::PropertyId::Width, Rml::Property(100.0f, Rml::Unit::PERCENT));
		spacer->SetProperty(Rml::PropertyId::Height, Rml::Property(0.0f, Rml::Unit::PX));
		spacer->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
		spacer->SetAttribute("data-pm", "spacer");
		return m_element->AppendChild(std::move(spacer));
	}

	void ElemList::setSpacer(Rml::Element* _spacer, const float _height)
	{
		if (_spacer->GetAttribute<float>("data-pm-h", -1.0f) != _height)
		{
			_spacer->SetAttribute("data-pm-h", _height);
			touchDom();
		}
		if (_height > 0.0f)
		{
			_spacer->SetProperty(Rml::PropertyId::Height, Rml::Property(_height, Rml::Unit::PX));
			_spacer->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::Block));
		}
		else
		{
			_spacer->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
		}
	}

	float ElemList::entryHeight()
	{
		if (!m_active.empty())
		{
			const auto h = m_active.begin()->second->getElement()->GetBox().GetSize(Rml::BoxArea::Margin).y;
			if (h > 0.0f)
				m_entryHeight = h;
		}
		if (m_entryHeight <= 0.0f && m_template)
		{
			// measure the template once, it is hidden from then on
			const auto h = m_template->GetBox().GetSize(Rml::BoxArea::Margin).y;
			if (h > 0.0f)
				m_entryHeight = h;
			else
				m_template->RemoveProperty(Rml::PropertyId::Display);
			if (m_entryHeight > 0.0f)
				m_template->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
		}
		return m_entryHeight;
	}

	ElemList::LayoutType ElemList::getLayoutType() const
	{
		if (!m_element)
			return LayoutType::List;
		const auto& v = m_element->GetComputedValues();
		const auto scrolls = [](const Rml::Style::Overflow _o) { return _o == Rml::Style::Overflow::Scroll || _o == Rml::Style::Overflow::Auto; };
		if (scrolls(v.overflow_y()))
			return LayoutType::List;
		return scrolls(v.overflow_x()) ? LayoutType::Grid : LayoutType::List;
	}

	Rml::Vector2f ElemList::entrySize()
	{
		if (!m_active.empty())
		{
			const auto s = m_active.begin()->second->getElement()->GetBox().GetSize(Rml::BoxArea::Margin);
			if (s.x > 0.0f && s.y > 0.0f)
				m_entrySize = s;
		}
		if ((m_entrySize.x <= 0.0f || m_entrySize.y <= 0.0f) && m_template)
		{
			// measure the template once, it is hidden from then on
			const auto s = m_template->GetBox().GetSize(Rml::BoxArea::Margin);
			if (s.x > 0.0f && s.y > 0.0f)
			{
				m_entrySize = s;
				m_template->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
			}
			else
			{
				m_template->RemoveProperty(Rml::PropertyId::Display);
			}
		}
		return m_entrySize;
	}

	uint32_t ElemList::getItemsPerColumn()
	{
		const auto size = entrySize();
		if (size.y <= 0.0f || !m_element)
			return 0;
		return static_cast<uint32_t>(m_element->GetBox().GetSize(Rml::BoxArea::Content).y / size.y);
	}

	void ElemList::releaseEntry(std::unique_ptr<ElemListEntry>&& _entry)
	{
		if (auto* p = _entry->getElement()->GetParentNode())
			_entry->giveElement(p->RemoveChild(_entry->getElement()));
		_entry->setListItem({});
		m_pool.push_back(std::move(_entry));
	}

	std::unique_ptr<ElemListEntry> ElemList::acquireEntry(const size_t _index)
	{
		std::unique_ptr<ElemListEntry> entry;
		if (!m_pool.empty())
		{
			entry = std::move(m_pool.back());
			m_pool.pop_back();
		}
		else
		{
			auto e = m_template->Clone();
			e->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::Block));
			e->SetAttribute("data-pm", "1");
			entry = std::make_unique<ElemListEntry>(*this, std::move(e));
		}
		const auto item = m_list.getEntry(_index);
		entry->setListItem(item);
		if (m_renderer && item)
			m_renderer(*entry->getElement(), *item);
		return entry;
	}

	void ElemList::releaseGrid()
	{
		touchDom();
		for (auto& [i, e] : m_active)
			releaseEntry(std::move(e));
		m_active.clear();
		for (auto& [i, c] : m_columns)
		{
			while (c->GetNumChildren())
				c->RemoveChild(c->GetChild(0));
			m_columnPool.push_back(m_element->RemoveChild(c));
		}
		m_columns.clear();
		m_gridKey = {};
	}

	void ElemList::setGridSpacer(Rml::Element* _spacer, const float _width)
	{
		if (_spacer->GetAttribute<float>("data-pm-w", -1.0f) != _width)
		{
			_spacer->SetAttribute("data-pm-w", _width);
			touchDom();
		}
		if (_width > 0.0f)
		{
			_spacer->SetProperty(Rml::PropertyId::Width, Rml::Property(_width, Rml::Unit::PX));
			_spacer->SetProperty(Rml::PropertyId::FlexBasis, Rml::Property(_width, Rml::Unit::PX));
			_spacer->SetProperty(Rml::PropertyId::FlexGrow, Rml::Property(0.0f, Rml::Unit::NUMBER));
			_spacer->SetProperty(Rml::PropertyId::FlexShrink, Rml::Property(0.0f, Rml::Unit::NUMBER));
			_spacer->SetProperty(Rml::PropertyId::Height, Rml::Property(100.0f, Rml::Unit::PERCENT));
			_spacer->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::Block));
		}
		else
		{
			_spacer->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
		}
	}

	// juceRmlUi::ElemList::updateLayoutGrid / updateActiveColumns
	void ElemList::updateGrid()
	{
		if (m_list.empty())
		{
			if (!m_columns.empty() || !m_active.empty())
				releaseGrid();
			setGridSpacer(m_spacerTL, 0);
			setGridSpacer(m_spacerBR, 0);
			m_element->SetScrollLeft(0.0f);
			return;
		}

		const auto size = entrySize();
		if (size.x <= 0.0f || size.y <= 0.0f)
			return;
		const auto perColumn = getItemsPerColumn();
		if (!perColumn)
			return;

		const auto content = m_element->GetBox().GetSize(Rml::BoxArea::Content);
		const auto total = (m_list.size() + perColumn - 1) / perColumn;
		const auto visibleColumns = static_cast<size_t>(content.x / size.x);

		auto scrollLeft = m_element->GetScrollLeft();
		if (visibleColumns >= total && scrollLeft != 0.0f)
		{
			scrollLeft = 0.0f;
			m_element->SetScrollLeft(0.0f);
		}

		auto first = static_cast<size_t>(scrollLeft / size.x);
		const auto last = std::min(static_cast<size_t>(std::ceil((scrollLeft + content.x) / size.x)), total - 1);
		if (last >= visibleColumns && first > last - visibleColumns)
			first = last - visibleColumns;

		const GridKey key{first, last, perColumn, m_list.size()};
		if (!(key == m_gridKey))
		{
			releaseGrid();
			m_gridKey = key;
			auto* doc = m_element->GetOwnerDocument();
			for (size_t c = first; c <= last; ++c)
			{
				Rml::ElementPtr col;
				if (!m_columnPool.empty())
				{
					col = std::move(m_columnPool.back());
					m_columnPool.pop_back();
				}
				else
				{
					col = doc->CreateElement("div");
					col->SetAttribute("data-pm", "column");
					col->SetProperty(Rml::PropertyId::FlexGrow, Rml::Property(0.0f, Rml::Unit::NUMBER));
					col->SetProperty(Rml::PropertyId::FlexShrink, Rml::Property(0.0f, Rml::Unit::NUMBER));
				}
				col->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::Block));
				col->SetProperty(Rml::PropertyId::FlexBasis, Rml::Property(size.x, Rml::Unit::PX));
				col->SetProperty(Rml::PropertyId::Width, Rml::Property(size.x, Rml::Unit::PX));
				auto* column = m_element->InsertBefore(std::move(col), m_spacerBR);
				m_columns.insert({c, column});

				const auto firstEntry = c * perColumn;
				const auto lastEntry = std::min(firstEntry + perColumn - 1, m_list.size() - 1);
				for (size_t j = firstEntry; j <= lastEntry; ++j)
				{
					auto entry = acquireEntry(j);
					column->AppendChild(entry->takeElement());
					m_active.insert({j, std::move(entry)});
				}
			}
			touchDom();
		}

		setGridSpacer(m_spacerTL, static_cast<float>(first) * size.x);
		setGridSpacer(m_spacerBR, last + 1 < total ? static_cast<float>(total - last - 1) * size.x : 0.0f);

		applyScrollTarget();
	}

	void ElemList::update()
	{
		if (!m_element || !m_template)
			return;

		if (getLayoutType() == LayoutType::Grid)
		{
			updateGrid();
			return;
		}

		if (m_list.empty())
		{
			updateActiveEntries(1, 0, false);
			setSpacer(m_spacerTL, 0);
			setSpacer(m_spacerBR, 0);
			m_template->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
			return;
		}

		const auto h = entryHeight();

		if (h <= 0.0f)
		{
			// nothing measured yet: show the first row so that the next layout can measure it
			updateActiveEntries(0, 0, false);
			return;
		}

		const auto viewHeight = m_element->GetBox().GetSize(Rml::BoxArea::Content).y;
		const auto scrollTop = m_element->GetScrollTop();

		auto first = static_cast<size_t>(scrollTop / h);
		auto last = static_cast<size_t>(std::ceil((scrollTop + viewHeight) / h));

		if (last - first + 1 >= m_list.size())
		{
			first = 0;
			last = m_list.size() - 1;
		}
		else if (last >= m_list.size())
		{
			const auto diff = last - (m_list.size() - 1);
			last = m_list.size() - 1;
			first = first > diff ? first - diff : 0;
		}

		updateActiveEntries(first, last, false);

		setSpacer(m_spacerTL, static_cast<float>(first) * h);
		setSpacer(m_spacerBR, last + 1 < m_list.size() ? static_cast<float>(m_list.size() - last - 1) * h : 0.0f);

		applyScrollTarget();
	}

	// juceRmlUi::ElemList::OnUpdate: two updates after scrollIntoView, the dummy at the target
	// entry's place is scrolled into view (nearest edge, smooth)
	void ElemList::applyScrollTarget()
	{
		if (!m_scrollTargetDirty || !m_scrollDummy)
			return;
		touchDom();
		if (--m_scrollTargetDirty)
			return;
		Rml::ScrollIntoViewOptions options(Rml::ScrollAlignment::Nearest, Rml::ScrollAlignment::Nearest,
			Rml::ScrollBehavior::Smooth, Rml::ScrollParentage::Closest);
		m_scrollDummy->ScrollIntoView(options);
	}

	void ElemList::updateActiveEntries(const size_t _first, size_t _last, const bool _force)
	{
		if (!m_list.empty() && _last >= m_list.size())
			_last = m_list.size() - 1;

		for (auto it = m_active.begin(); it != m_active.end();)
		{
			const auto i = it->first;
			if (_force || i < _first || i > _last)
			{
				touchDom();
				auto entry = std::move(it->second);
				if (auto* p = entry->getElement()->GetParentNode())
					entry->giveElement(p->RemoveChild(entry->getElement()));
				entry->setListItem({});
				m_pool.push_back(std::move(entry));
				it = m_active.erase(it);
			}
			else
			{
				++it;
			}
		}

		if (m_list.empty() || _first > _last)
			return;

		for (size_t i = _first; i <= _last; ++i)
		{
			if (m_active.count(i))
				continue;

			std::unique_ptr<ElemListEntry> entry;
			if (!m_pool.empty())
			{
				entry = std::move(m_pool.back());
				m_pool.pop_back();
			}
			else
			{
				auto e = m_template->Clone();
				e->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::Block));
				e->SetAttribute("data-pm", "1");
				entry = std::make_unique<ElemListEntry>(*this, std::move(e));
			}

			touchDom();
			const auto item = m_list.getEntry(i);
			entry->setListItem(item);
			if (m_renderer && item)
				m_renderer(*entry->getElement(), *item);

			const auto itNext = m_active.lower_bound(i + 1);
			auto* before = itNext != m_active.end() ? itNext->second->getElement() : m_spacerBR;
			m_element->InsertBefore(entry->takeElement(), before);
			m_active.insert({i, std::move(entry)});
		}
	}

	void ElemList::refreshRows()
	{
		touchDom();
		for (auto& [i, e] : m_active)
		{
			if (m_renderer && e->getListItem())
				m_renderer(*e->getElement(), *e->getListItem());
		}
	}

	// juceRmlUi::ElemList::scrollIntoView: place the scroll dummy where the entry is (a grid by
	// column and row), scroll to it once the layout caught up
	bool ElemList::scrollIntoView(const size_t _index)
	{
		if (_index == List::InvalidIndex || !m_scrollDummy)
			return false;
		const auto size = entrySize();
		float x = 0.0f, y = static_cast<float>(_index) * size.y;
		if (getLayoutType() == LayoutType::Grid)
		{
			if (const auto perColumn = getItemsPerColumn())
			{
				x = static_cast<float>(_index / perColumn) * size.x;
				y = static_cast<float>(_index % perColumn) * size.y;
			}
		}
		m_scrollDummy->SetProperty(Rml::PropertyId::Left, Rml::Property(x, Rml::Unit::PX));
		m_scrollDummy->SetProperty(Rml::PropertyId::Top, Rml::Property(y, Rml::Unit::PX));
		m_scrollDummy->SetProperty(Rml::PropertyId::Width, Rml::Property(size.x, Rml::Unit::PX));
		m_scrollDummy->SetProperty(Rml::PropertyId::Height, Rml::Property(size.y, Rml::Unit::PX));
		m_scrollTargetDirty = 2;
		touchDom();
		return true;
	}

	void ElemList::ProcessEvent(Rml::Event& _event)
	{
		switch (_event.GetId())
		{
		case Rml::EventId::Scroll:
			update();
			break;
		case Rml::EventId::Mousescroll:
			{
				// a grid scrolls horizontally: the vertical wheel moves it sideways
				if (m_redirectingWheel || getLayoutType() != LayoutType::Grid)
					break;
				const auto dy = _event.GetParameter("wheel_delta_y", 0.0f);
				if (dy == 0.0f)
					break;
				_event.StopPropagation();
				m_redirectingWheel = true;
				if (auto* ctx = m_element->GetContext())
					ctx->ProcessMouseWheel(Rml::Vector2f(dy, 0.0f), 0);
				m_redirectingWheel = false;
			}
			break;
		case Rml::EventId::Keydown:
			{
				const auto key = helper::getKeyIdentifier(_event);
				const auto grid = getLayoutType() == LayoutType::Grid;
				const auto last = m_list.handleNavigationKey(key, helper::isCommandKey(_event), helper::isShiftKey(_event), grid ? getItemsPerColumn() : 0);
				if (last != List::InvalidIndex)
				{
					_event.StopPropagation();
					scrollIntoView(last);
				}
			}
			break;
		default:
			break;
		}
	}

	void ElemList::onEntryClicked(ElemListEntry& _entry, const Rml::Event& _event)
	{
		const auto& item = _entry.getListItem();
		if (!item)
			return;

		if (helper::isShiftKey(_event) && m_list.getMultiselect())
		{
			if (m_list.selectRangeViaShiftKey(item->getIndex()))
				return;
		}
		m_list.setSelected(item->getIndex(), true, helper::isCommandKey(_event));
		m_element->Focus();
	}

	void ElemList::onEntryContextMenu(ElemListEntry& _entry, const Rml::Event& _event)
	{
		const auto& item = _entry.getListItem();
		if (item && !item->isSelected())
			m_list.setSelectedIndices({item->getIndex()});
		if (m_contextMenu)
			m_contextMenu(_event);
	}

	std::vector<ElemListEntry*> ElemList::getActiveEntries() const
	{
		std::vector<ElemListEntry*> result;
		for (const auto& [i, e] : m_active)
			result.push_back(e.get());
		return result;
	}
}
