#pragma once

// A popup menu in the document: div.menubox.dialogbox > div.menucolumn > div.menuitem, with the
// pseudo classes :checked, :disabled, :separator, :submenu and :active that the product skins
// style. Mirrors juceRmlUi::Menu (rmlMenu.h) on Pulp's RmlUi; openPopupWindow, the framework-drawn
// variant, has no counterpart here.

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/ObserverPtr.h>
#include <RmlUi/Core/Types.h>

#include "rml_listener.h"

namespace Rml
{
	class Element;
	class Event;
}

namespace pulpPatchManagerUi::rml
{
	class Menu : Rml::EventListener, public std::enable_shared_from_this<Menu>
	{
	public:
		static constexpr uint32_t UnknownItemsPerColumn = std::numeric_limits<uint32_t>::max();

		Menu() = default;
		Menu(Menu&&) noexcept = default;
		Menu(const Menu&) = delete;
		~Menu() override;

		Menu& operator = (Menu&&) noexcept = default;
		Menu& operator = (const Menu&) = delete;

		void addEntry(const std::string& _name, std::function<void()> _action);
		void addEntry(const std::string& _name, bool _checked, std::function<void()> _action);
		void addEntry(const std::string& _name, bool _enabled, bool _checked, std::function<void()> _action, const std::string& _className = {});
		void addSeparator();
		void addSubMenu(const std::string& _name, const std::shared_ptr<Menu>& _subMenu);
		void addSubMenu(const std::string& _name, Menu&& _subMenu) { addSubMenu(_name, std::make_shared<Menu>(std::move(_subMenu))); }

		void clear() { m_entries.clear(); }
		bool empty() const { return m_entries.empty(); }

		void open(Rml::Element* _parent, const Rml::Vector2f& _position, uint32_t _itemsPerColumn);
		void close();
		bool isOpen() const;

		void ProcessEvent(Rml::Event& _event) override;

		// keeps the menu alive until it closes
		void runModal(Rml::Element* _parent, const Rml::Vector2f& _position, uint32_t _itemsPerColumn = 32);
		void runModal(const Rml::Event& _mouseEvent, uint32_t _itemsPerColumn = 32);

		// closes every menu opened with runModal (the UI showing them goes away)
		static void closeAllModal();
		static bool anyModalOpen();

		uint32_t getItemsPerColumn() const { return m_itemsPerColumn; }
		uint32_t getItemsPerColumn(uint32_t _default) const;
		void setItemsPerColumn(const uint32_t _itemsPerColumn) { m_itemsPerColumn = _itemsPerColumn; }

	private:
		void closeAll();
		void setParentMenu(const std::shared_ptr<Menu>& _menu) { m_parentMenu = _menu; }
		void openSubmenu(const Rml::ObserverPtr<Rml::Element>& _parentEntry, const std::shared_ptr<Menu>& _submenu);
		void closeSubmenu();
		bool isChildOfThis(const Rml::Element* _elem, bool _checkSubmenu = true, bool _checkParentmenu = true) const;

		struct Entry
		{
			std::string name;
			bool checked = false;
			bool separator = false;
			bool enabled = true;
			std::function<void()> action;
			std::shared_ptr<Menu> submenu;
			std::string className;
		};

		std::vector<Entry> m_entries;
		Rml::ObserverPtr<Rml::Element> m_root;
		Rml::ObserverPtr<Rml::Element> m_document;

		std::shared_ptr<Menu> m_subMenu;
		Rml::ObserverPtr<Rml::Element> m_subMenuParentEntry;
		std::shared_ptr<Menu> m_parentMenu;

		Delayed::Id m_openSubmenuDelay = 0;
		Rml::Element* m_openSubmenuDelayElement = nullptr;

		uint32_t m_itemsPerColumn = UnknownItemsPerColumn;
	};
}
