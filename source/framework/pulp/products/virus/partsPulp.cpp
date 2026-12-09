// The Virus part MIDI channel menu in the Pulp build: the original build shows it as a the framework's PopupMenu type (PartsJuce.cpp),
// drawn by framework; here it is a juceRmlUi::Menu like the rest of the Virus menus, with the same items, order, checked
// entry and actions (Parts.cpp builds them for both)

#include "virusJucePlugin/Parts.h"

#include "juceRmlUi/rmlMenu.h"

namespace genericVirusUI
{
	void Parts::showMenu(const std::vector<MenuItem>& _items, const Rml::Event& _mouseEvent)
	{
		juceRmlUi::Menu menu;

		for (const auto& item : _items)
			menu.addEntry(item.name, true, item.checked, item.action);

		menu.runModal(_mouseEvent);
	}
}
