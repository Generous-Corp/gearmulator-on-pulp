#pragma once

// The element side of a list: rows are DOM clones of the first <listentry> child
// of the <list> element, created only for the visible range between two spacers
// and reused while scrolling. A list that scrolls horizontally (overflow-x) is a
// grid: entries fill columns of the list's height, and only the visible columns
// exist. Mirrors juceRmlUi::ElemList / ElemListEntry.

#include <functional>
#include <map>
#include <memory>
#include <vector>

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/EventListener.h>

#include "rml_drag.h"
#include "rml_list.h"

namespace pulpPatchManagerUi::rml
{
	class ElemList;

	// a row is a drag source and a drag target; what it drags and takes is decided by the list's drag hooks
	class ElemListEntry final : public Rml::EventListener, public DragSource, public DragTarget
	{
	public:
		ElemListEntry(ElemList& _list, Rml::ElementPtr&& _element);
		~ElemListEntry() override;

		Rml::Element* getElement() const { return m_raw; }
		Rml::ElementPtr takeElement() { return std::move(m_owned); }
		void giveElement(Rml::ElementPtr&& _e) { m_owned = std::move(_e); }

		void setListItem(const List::EntryPtr& _entry);
		const List::EntryPtr& getListItem() const { return m_entry; }

		void ProcessEvent(Rml::Event& _event) override;

		void updateState();

		// position of the entry it shows, or SIZE_MAX
		size_t getIndex() const;

		std::unique_ptr<DragData> createDragData() override;
		bool canDrop(const Rml::Event& _event, const DragSource* _source) override;
		bool canDropFiles(const Rml::Event& _event, const std::vector<std::string>& _files) override;
		void drop(const Rml::Event& _event, const DragSource* _source, const DragData* _data) override;
		void dropFiles(const Rml::Event& _event, const FileDragData* _data, const std::vector<std::string>& _files) override;

	private:
		ElemList& m_list;
		Rml::ElementPtr m_owned;	// while detached
		Rml::Element* m_raw = nullptr;
		List::EntryPtr m_entry;
		baseLib::EventListener<ListEntry*, bool> m_onSelected;
	};

	class ElemList final : public Rml::EventListener
	{
	public:
		// fills a row element with the content of an entry
		using Renderer = std::function<void(Rml::Element&, ListEntry&)>;
		using ContextMenu = std::function<void(const Rml::Event&)>;

		// drag and drop of the rows: unset hooks make a row neither drag nor take anything
		struct DragHooks
		{
			std::function<std::unique_ptr<DragData>(size_t)> createDragData;
			std::function<bool(ElemListEntry&, const Rml::Event&, const DragSource*)> canDrop;
			std::function<bool(ElemListEntry&, const Rml::Event&, const std::vector<std::string>&)> canDropFiles;
			std::function<void(ElemListEntry&, const Rml::Event&, const DragSource*, const DragData*)> drop;
			std::function<void(ElemListEntry&, const Rml::Event&, const std::vector<std::string>&)> dropFiles;
		};

		enum class LayoutType { List, Grid };

		explicit ElemList(Rml::Element* _listElement);
		~ElemList() override;

		ElemList(const ElemList&) = delete;
		ElemList& operator = (const ElemList&) = delete;

		void setRenderer(Renderer _renderer) { m_renderer = std::move(_renderer); }
		void setContextMenu(ContextMenu _menu) { m_contextMenu = std::move(_menu); }
		void setDragHooks(DragHooks _hooks) { m_dragHooks = std::move(_hooks); }
		const DragHooks& getDragHooks() const { return m_dragHooks; }

		List& getList() { return m_list; }
		Rml::Element* getElement() const { return m_element; }

		// virtualisation; call once per frame, after a layout
		void update();
		void refreshRows();	// the content of the entries changed, render the visible rows again

		bool scrollIntoView(size_t _index);

		void ProcessEvent(Rml::Event& _event) override;

		void onEntryClicked(ElemListEntry& _entry, const Rml::Event& _event);
		void onEntryContextMenu(ElemListEntry& _entry, const Rml::Event& _event);

		std::vector<ElemListEntry*> getActiveEntries() const;

		LayoutType getLayoutType() const;
		uint32_t getItemsPerColumn();

	private:
		float entryHeight();
		Rml::Vector2f entrySize();
		void updateGrid();
		void releaseGrid();
		void setGridSpacer(Rml::Element* _spacer, float _width);
		void applyScrollTarget();
		void releaseEntry(std::unique_ptr<ElemListEntry>&& _entry);
		std::unique_ptr<ElemListEntry> acquireEntry(size_t _index);
		void setSpacer(Rml::Element* _spacer, float _height);
		Rml::Element* createSpacer();
		void updateActiveEntries(size_t _first, size_t _last, bool _force);

		Rml::Element* m_element;
		Rml::Element* m_template = nullptr;
		Rml::Element* m_spacerTL = nullptr;
		Rml::Element* m_spacerBR = nullptr;

		List m_list;
		Renderer m_renderer;
		ContextMenu m_contextMenu;
		DragHooks m_dragHooks;

		std::map<size_t, std::unique_ptr<ElemListEntry>> m_active;
		std::vector<std::unique_ptr<ElemListEntry>> m_pool;

		float m_entryHeight = 0.0f;
		Rml::Vector2f m_entrySize{0.0f, 0.0f};

		// grid: the visible columns and what they were built for
		std::map<size_t, Rml::Element*> m_columns;
		std::vector<Rml::ElementPtr> m_columnPool;
		struct GridKey { size_t first = 1, last = 0, perColumn = 0, total = 0; bool operator == (const GridKey&) const = default; };
		GridKey m_gridKey;
		bool m_redirectingWheel = false;
		bool m_dirty = true;
		Rml::Element* m_scrollDummy = nullptr;
		uint32_t m_scrollTargetDirty = 0;

		baseLib::EventListener<List*> m_onEntriesChanged;
	};
}
