// Pulp counterparts of juceRmlUi/rmlMenuJuce.cpp and rmlElemComboBoxJuce.cpp: the
// lists upstream shows in a framework popup window instead of inside the document
// (combo boxes with popup="window", Menu::openPopupWindow). Only the 88emu player asks
// for that; the plug-in skins use the in-document lists. Until the player is ported
// (it brings the popup surface), they open inside the document.

#include "juceRmlUi/rmlElemComboBox.h"
#include "juceRmlUi/rmlMenu.h"

#include <cstdio>

namespace juceRmlUi
{
	namespace
	{
		void logOnce()
		{
			static bool logged = false;
			if (logged)
				return;
			logged = true;
			std::fprintf(stderr, "[pulp-native] popup windows are shown inside the document in this build\n");
		}
	}

	void Menu::openPopupWindow(const Rml::Element* _parent, const Rml::Vector2f& _position, const Rml::Vector2f&)
	{
		logOnce();
		open(_parent, _position, 16);
	}

	void ElemComboBox::openPopupWindow()
	{
		logOnce();

		m_menu.reset(new Menu());

		const auto currentValue = static_cast<int>(getValue());

		for (auto& option : m_options)
		{
			if (option.text.empty())
				continue;

			m_menu->addEntry(option.text, option.value == currentValue, [this, v = option.value]
			{
				setValue(static_cast<float>(v));
			});
		}

		m_menu->open(this, GetAbsoluteOffset(Rml::BoxArea::Border), getProperty("items-per-column", 16));
	}
}
