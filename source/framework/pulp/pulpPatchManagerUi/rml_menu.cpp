#include "rml_menu.h"

#include "rml_elem_tree.h"	// helper
#include "rml_tree.h"		// touchDom

#include <algorithm>
#include <set>

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/StringUtilities.h>

namespace pulpPatchManagerUi::rml
{
	namespace
	{
		constexpr double g_openSubmenuDelay = 0.5;	// seconds

		// menus run modally stay alive while open; closed ones are released on the next tick, as a
		// menu closes from inside its own event handlers
		// never destroyed: a static destructor would run after the plug-in's RmlUi has gone
		std::set<std::shared_ptr<Menu>>& modalMenus() { static auto* m = new std::set<std::shared_ptr<Menu>>(); return *m; }

		bool isChildOf(const Rml::Element* _parent, const Rml::Element* _child)
		{
			for (auto* e = _child; e; e = e->GetParentNode())
				if (e == _parent)
					return true;
			return false;
		}
	}

	Menu::~Menu()
	{
		close();
	}

	void Menu::addEntry(const std::string& _name, std::function<void()> _action)
	{
		addEntry(_name, false, std::move(_action));
	}

	void Menu::addEntry(const std::string& _name, const bool _checked, std::function<void()> _action)
	{
		m_entries.push_back({_name, _checked, false, true, std::move(_action), {}});
	}

	void Menu::addEntry(const std::string& _name, const bool _enabled, const bool _checked, std::function<void()> _action, const std::string& _className)
	{
		m_entries.push_back({_name, _checked, false, _enabled, std::move(_action), {}, _className});
	}

	void Menu::addSeparator()
	{
		m_entries.push_back({{}, false, true, true, {}, {}});
	}

	void Menu::addSubMenu(const std::string& _name, const std::shared_ptr<Menu>& _subMenu)
	{
		if (_subMenu)
			m_entries.push_back({_name, false, false, true, {}, _subMenu});
	}

	void Menu::open(Rml::Element* _parent, const Rml::Vector2f& _position, const uint32_t _itemsPerColumn)
	{
		if (isOpen())
			close();

		const auto itemsPerColumn = getItemsPerColumn(_itemsPerColumn);
		if (m_itemsPerColumn == UnknownItemsPerColumn && itemsPerColumn != UnknownItemsPerColumn)
			m_itemsPerColumn = itemsPerColumn;

		auto* context = _parent->GetContext();
		auto* doc = _parent->GetOwnerDocument();

		auto menu = doc->CreateElement("div");
		menu->SetClass("menubox", true);
		menu->SetClass("dialogbox", true);

		uint32_t counter = 0;
		Rml::Element* column = nullptr;

		for (const auto& entry : m_entries)
		{
			// ignore separators at start/end of a column
			if (entry.separator && (counter == 0 || counter == (itemsPerColumn - 1)))
				continue;

			if (counter == 0)
			{
				auto c = doc->CreateElement("div");
				c->SetClass("menucolumn", true);
				column = menu->AppendChild(std::move(c), true);
			}
			++counter;
			if (counter == itemsPerColumn)
				counter = 0;

			auto div = doc->CreateElement("div");
			div->SetClass("menuitem", true);
			if (!entry.className.empty())
				div->SetClass(entry.className, true);

			if (entry.submenu)
				div->SetPseudoClass("submenu", true);
			if (entry.checked)
				div->SetPseudoClass("checked", true);
			else if (entry.separator)
				div->SetPseudoClass("separator", true);
			if (!entry.enabled)
				div->SetPseudoClass("disabled", true);

			auto* item = div.get();
			if (entry.submenu)
			{
				const auto parent = item->GetObserverPtr();
				LambdaListener::add(item, Rml::EventId::Mouseover, [this, parent, submenu = entry.submenu](Rml::Event&)
				{
					closeSubmenu();
					Delayed::cancel(m_openSubmenuDelay);
					m_openSubmenuDelayElement = parent.get();
					m_openSubmenuDelay = Delayed::schedule(g_openSubmenuDelay, [weakSelf = weak_from_this(), parent, submenu]
					{
						if (const auto self = weakSelf.lock(); self && parent)
						{
							self->m_openSubmenuDelay = 0;
							self->openSubmenu(parent, submenu);
						}
					});
				});
				LambdaListener::add(item, Rml::EventId::Mouseout, [this, parent](Rml::Event&)
				{
					if (m_openSubmenuDelay && m_openSubmenuDelayElement == parent.get())
					{
						Delayed::cancel(m_openSubmenuDelay);
						m_openSubmenuDelay = 0;
					}
				});
			}
			else
			{
				LambdaListener::add(item, Rml::EventId::Mouseover, [this](Rml::Event&) { closeSubmenu(); });
			}

			if (!entry.separator && entry.action && entry.enabled)
			{
				LambdaListener::add(item, Rml::EventId::Click, [weakSelf = weak_from_this(), action = entry.action](Rml::Event& _event)
				{
					// the action may tear down the document this menu lives in: keep the menu and a copy
					// of the action on the stack
					const auto self = weakSelf.lock();
					const auto fn = action;
					fn();
					_event.StopPropagation();
					if (self)
						self->closeAll();
				});
			}

			// no other context menu opens on a right click on an entry of an open menu
			LambdaListener::add(item, Rml::EventId::Mousedown, [](Rml::Event& _event)
			{
				if (helper::isContextMenu(_event))
					_event.StopPropagation();
			});

			div->SetInnerRML(Rml::StringUtilities::EncodeRml(entry.name));
			column->AppendChild(std::move(div), true);
		}

		menu->SetProperty("position", "absolute");
		menu->SetProperty("left", std::to_string(_position.x) + "px");
		menu->SetProperty("top", std::to_string(_position.y) + "px");

		auto* root = doc->AppendChild(std::move(menu), true);
		m_root = root->GetObserverPtr();
		touchDom();

		// keep the menu inside the document
		doc->UpdateDocument();
		const auto dims = doc->GetBox().GetSize(Rml::BoxArea::Border);
		const auto ctxDims = context ? Rml::Vector2f(context->GetDimensions()) : dims;
		const auto limit = Rml::Vector2f(std::max(dims.x, 1.0f), std::max(dims.y, 1.0f));
		(void)ctxDims;
		const auto size = root->GetBox().GetSize(Rml::BoxArea::Border);
		if (_position.x + size.x > limit.x)
			root->SetProperty("left", std::to_string(std::max(0.0f, limit.x - size.x)) + "px");
		if (_position.y + size.y > limit.y)
			root->SetProperty("top", std::to_string(std::max(0.0f, limit.y - size.y)) + "px");

		m_document = doc->GetObserverPtr();
		doc->AddEventListener(Rml::EventId::Mousedown, this, true);
		doc->AddEventListener(Rml::EventId::Keydown, this, true);
		root->AddEventListener(Rml::EventId::Mouseover, this);
	}

	void Menu::close()
	{
		closeSubmenu();
		if (m_openSubmenuDelay)
		{
			Delayed::cancel(m_openSubmenuDelay);
			m_openSubmenuDelay = 0;
		}

		auto* root = m_root.get();
		m_root.reset();

		if (root)
			root->RemoveEventListener(Rml::EventId::Mouseover, this);

		if (auto* document = m_document.get())
		{
			document->RemoveEventListener(Rml::EventId::Mousedown, this, true);
			document->RemoveEventListener(Rml::EventId::Keydown, this, true);
		}
		m_document.reset();
		m_parentMenu = nullptr;

		if (root)
		{
			touchDom();
			if (auto* parent = root->GetParentNode())
				parent->RemoveChild(root);
		}

		// a modal menu is released on the next tick
		auto& modal = modalMenus();
		for (const auto& m : modal)
		{
			if (m.get() == this)
			{
				auto keep = m;
				modal.erase(keep);
				Delayed::schedule(0.0, [keep] {});
				break;
			}
		}
	}

	bool Menu::isOpen() const
	{
		return m_root.get() != nullptr;
	}

	void Menu::ProcessEvent(Rml::Event& _event)
	{
		switch (_event.GetId())
		{
		case Rml::EventId::Mousedown:
			if (isChildOfThis(_event.GetTargetElement()))
				return;
			close();
			break;
		case Rml::EventId::Keydown:
			if (helper::getKeyIdentifier(_event) == Rml::Input::KI_ESCAPE)
			{
				closeAll();
				_event.StopPropagation();
			}
			break;
		default:
			break;
		}
	}

	bool Menu::anyModalOpen()
	{
		return !modalMenus().empty();
	}

	void Menu::closeAllModal()
	{
		const auto menus = modalMenus();	// close() removes each from the set
		for (const auto& m : menus)
			m->close();
		modalMenus().clear();
	}

	void Menu::runModal(Rml::Element* _parent, const Rml::Vector2f& _position, const uint32_t _itemsPerColumn)
	{
		if (isOpen() || !_parent)
			return;
		auto m = std::make_shared<Menu>(std::move(*this));
		modalMenus().insert(m);
		m->open(_parent, _position, _itemsPerColumn);
	}

	void Menu::runModal(const Rml::Event& _mouseEvent, const uint32_t _itemsPerColumn)
	{
		runModal(_mouseEvent.GetTargetElement(), helper::getMousePos(_mouseEvent), _itemsPerColumn);
	}

	uint32_t Menu::getItemsPerColumn(const uint32_t _default) const
	{
		const auto r = getItemsPerColumn();
		return r == UnknownItemsPerColumn ? _default : r;
	}

	void Menu::closeAll()
	{
		if (!m_parentMenu)
		{
			close();
			return;
		}
		const auto p = m_parentMenu;
		m_parentMenu.reset();
		p->closeAll();
	}

	void Menu::openSubmenu(const Rml::ObserverPtr<Rml::Element>& _parentEntry, const std::shared_ptr<Menu>& _submenu)
	{
		if (m_subMenu == _submenu)
			return;
		closeSubmenu();
		m_subMenu = _submenu;
		m_subMenuParentEntry = _parentEntry;
		if (!m_subMenu || !_parentEntry)
			return;

		m_subMenuParentEntry->SetPseudoClass("active", true);

		auto pos = _parentEntry->GetAbsoluteOffset(Rml::BoxArea::Border);
		const auto size = _parentEntry->GetBox().GetSize(Rml::BoxArea::Border);
		pos += Rml::Vector2f(size.x, 0);
		m_subMenu->open(_parentEntry.get(), pos, getItemsPerColumn());
		m_subMenu->setParentMenu(shared_from_this());
	}

	void Menu::closeSubmenu()
	{
		if (m_subMenu)
			m_subMenu->close();
		m_subMenu.reset();
		if (m_subMenuParentEntry)
			m_subMenuParentEntry->SetPseudoClass("active", false);
		m_subMenuParentEntry.reset();
	}

	bool Menu::isChildOfThis(const Rml::Element* _elem, const bool _checkSubmenu, const bool _checkParentmenu) const
	{
		if (!_elem)
			return false;
		if (m_root && isChildOf(m_root.get(), _elem))
			return true;
		if (_checkSubmenu && m_subMenu && m_subMenu->isChildOfThis(_elem, true, false))
			return true;
		if (_checkParentmenu && m_parentMenu && m_parentMenu->isChildOfThis(_elem, false, true))
			return true;
		return false;
	}
}
