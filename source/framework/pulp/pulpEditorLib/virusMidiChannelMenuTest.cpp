// The Virus part MIDI channel menu in the Pulp build, against the original build's item list. Both builds get their
// entries from Parts::selectPartMidiChannel (Parts.cpp); the original build adds them to a the framework's PopupMenu type one by one
// (PartsJuce.cpp), so its list is: 16 entries, "Global Midi Channel  1".."16" in single mode (part 1 only; other
// parts open no menu), "Midi Channel  1".."16" in multi mode for every part, the entry of the current channel
// checked, and an entry sets the part's (multi) or the global (single) MIDI channel parameter to its index. The
// Pulp build shows them in a juceRmlUi::Menu: this test right-clicks the part select buttons of the product's own
// skin and reads the menu's entries, checked state and the parameter an entry sets. The look is not compared (framework
// draws its popup itself). ROM-free: the device does not start; the parameters and the editor do.

#include "editorWindowPulp.h"
#include "configPulp.h"

#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"
#include "jucePluginLib/controller.h"
#include "jucePluginLib/parameter.h"

#include "juceRmlUi/rmlHelper.h"

#include "virusJucePlugin/ParameterNames.h"
#include "virusLib/microcontrollerTypes.h"

#include "RmlUi/Core/Element.h"
#include "RmlUi/Core/ElementDocument.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();

namespace
{
	int g_failures = 0;
	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	std::vector<Rml::Element*> menuItems(Rml::ElementDocument* _doc)
	{
		Rml::ElementList list;
		_doc->QuerySelectorAll(list, ".menuitem");
		return {list.begin(), list.end()};
	}

	void rightClick(Rml::Element* _e)
	{
		const auto pos = _e->GetAbsoluteOffset(Rml::BoxArea::Border) + _e->GetBox().GetSize(Rml::BoxArea::Border) * 0.5f;
		Rml::Dictionary params;
		params["button"] = 1;
		params["mouse_x"] = static_cast<int>(pos.x);
		params["mouse_y"] = static_cast<int>(pos.y);
		_e->DispatchEvent(Rml::EventId::Mousedown, params);
	}

	void closeMenu(Rml::ElementDocument* _doc)
	{
		// a left press anywhere outside the menu closes it, as a user's click does
		Rml::Dictionary params;
		params["button"] = 0;
		_doc->DispatchEvent(Rml::EventId::Mousedown, params);
	}

	// the menu a right-click on _button opens, checked against the original build's list; picks _pick and returns the
	// parameter's value after it
	void checkMenu(Rml::ElementDocument* _doc, Rml::Element* _button, pluginLib::Parameter* _param, const std::string& _prefix,
		const std::string& _label, const int _pick)
	{
		// a channel that is not the default, so the checked entry has to follow the parameter
		const int current = (_pick + 3) % 16;
		_param->setUnnormalizedValueNotifyingHost(current, pluginLib::Parameter::Origin::Ui);
		rightClick(_button);
		const auto items = menuItems(_doc);
		check(items.size() == 16, _label + ": 16 entries (" + std::to_string(items.size()) + ")");
		if (items.size() != 16)
		{
			closeMenu(_doc);
			return;
		}
		bool names = true;
		int checkedCount = 0, checkedIndex = -1;
		for (size_t i = 0; i < items.size(); ++i)
		{
			const auto expected = _prefix + ' ' + std::to_string(i + 1);
			if (items[i]->GetInnerRML() != Rml::StringUtilities::EncodeRml(expected))
			{
				names = false;
				std::printf("     entry %zu: '%s', expected '%s'\n", i, items[i]->GetInnerRML().c_str(), expected.c_str());
			}
			if (items[i]->IsPseudoClassSet("checked"))
			{
				++checkedCount;
				checkedIndex = static_cast<int>(i);
			}
		}
		check(names, _label + ": the entries are '" + _prefix + " 1'..'16' in order");
		check(checkedCount == 1 && checkedIndex == _param->getUnnormalizedValue(), _label + ": one entry checked, the current channel (" +
			std::to_string(checkedIndex) + " vs " + std::to_string(_param->getUnnormalizedValue()) + ")");
		Rml::Dictionary none;
		items[static_cast<size_t>(_pick)]->DispatchEvent(Rml::EventId::Click, none);
		check(_param->getUnnormalizedValue() == _pick, _label + ": entry " + std::to_string(_pick + 1) + " sets the channel to " +
			std::to_string(_pick) + " (" + std::to_string(_param->getUnnormalizedValue()) + ")");
		check(menuItems(_doc).empty(), _label + ": the menu closes after the pick");
	}
}

int main()
{
	namespace fs = std::filesystem;
	const auto root = fs::temp_directory_path() / ("pulpVirusMidiChannelMenuTest-" + std::to_string(::getpid()));
	fs::create_directories(root);
	setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
	genericUI::MessageBox::setHeadless(true);
	{
		auto seed = jucePluginEditorLib::createConfigPulp((root / "The Usual Suspects" / (std::string(GM_TEST_PRODUCT) + ".pulp") / "config" / (std::string(GM_TEST_PRODUCT) + ".xml")).string());
		seed->setValue("disclaimerSeen", true);
		seed->saveIfNeeded();
	}

	{
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<jucePluginEditorLib::Processor*>(base.get());
		check(processor != nullptr, "gmCreateProcessor gives an editor processor");
		if (!processor)
			return 1;
		jucePluginEditorLib::EditorWindowPulp window(*processor);
		auto* editor = window.getState().getEditor();
		auto* doc = editor ? editor->getDocument() : nullptr;
		check(doc != nullptr, "the editor and its document exist");
		if (!doc)
			return 1;

		std::vector<Rml::Element*> select;
		juceRmlUi::helper::findChildren(select, doc, "SelectPart", 16);
		check(select.size() >= 2, "the skin has part select buttons (" + std::to_string(select.size()) + ")");
		if (select.size() < 2)
			return 1;

		auto& controller = processor->getController();
		auto* playMode = controller.getParameter(virus::g_paramPlayMode, 0);
		auto* global = controller.getParameter(virus::g_paramMidiChannel, 0);
		check(playMode && global, "the play mode and MIDI channel parameters exist");
		if (!playMode || !global)
			return 1;

		// single mode: part 1 opens the global channel menu, other parts open none
		playMode->setUnnormalizedValueNotifyingHost(virusLib::PlayModeSingle, pluginLib::Parameter::Origin::Ui);
		checkMenu(doc, select[0], global, "Global Midi Channel ", "single mode, part 1", 4);
		rightClick(select[1]);
		check(menuItems(doc).empty(), "single mode, part 2: no menu");
		closeMenu(doc);

		// multi mode: each part opens its own channel menu
		playMode->setUnnormalizedValueNotifyingHost(virusLib::PlayModeMulti, pluginLib::Parameter::Origin::Ui);
		auto* part2 = controller.getParameter(virus::g_paramPartMidiChannel, 1);
		check(part2 != nullptr, "multi mode: part 2's MIDI channel parameter exists");
		if (part2)
			checkMenu(doc, select[1], part2, "Midi Channel ", "multi mode, part 2", 9);
	}

	std::error_code ec;
	fs::remove_all(root, ec);
	std::printf("%s\n", g_failures ? "FAILED" : "all ok");
	return g_failures ? 1 : 0;
}
