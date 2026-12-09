// The skin rows of the conformance spec (lua-skin-conformance-spec.md SK-3..SK-8) and the legacy JSON skin
// alert, on Nodal's processor and editor, unchanged, in the Pulp editor window, headless. Data folders live
// under a temporary TUS_DATA_FOLDER; dialogs go to a test presenter that records them and presses OK.
//
//   SK-5 export   the exported skin's files equal the compiled binary data byte for byte
//                 (self-control: one exported file changed by a byte is reported)
//   SK-4 user     the exported copy with one RCSS colour changed loads, and shows the colour; after the
//                 folder is deleted the next load falls back to the built-in skin, with an alert
//   SK-3 switch   built-in -> user -> built-in in the open window: the editor reloads, the window stays,
//                 parameter values and the current part are unchanged
//   SK-7 persist  the chosen skin is in the config and a new processor opens with it
//   SK-6 F5       F5 reloads the skin when reloadSkinViaF5 is set, and does not when it is unset
//   SK-8 broken   a skin whose root RML does not parse: no crash, and an alert reports it (whether the load then
//                 falls back depends on the product's editor, as in the original; printed, not asserted)
//   JSON          a legacy .json skin alerts with the "open it once in the original" text and falls back
//
// Exit 0 when every row passes; each check prints ok/FAIL.

#include "editorWindowPulp.h"
#include "configPulp.h"
#include "pulpMessageBox.h"

#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"

#include "jucePluginLib/controller.h"
#include "jucePluginLib/parameter.h"

#include "juceRmlUi/juceRmlComponent.h"

#include "RmlUi/Core/Context.h"
#include "RmlUi/Core/ElementDocument.h"
#include "RmlUi/Core/Input.h"
#include "RmlUi/Core/ComputedValues.h"

#include <pulp/platform/alert.hpp>

#include <CoreFoundation/CoreFoundation.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <unistd.h>

// the product under test (its processor's name): Nodal unless the build names another
#ifndef GM_TEST_PRODUCT
#define GM_TEST_PRODUCT "NodalRed2x"
#endif

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();

namespace
{
	namespace fs = std::filesystem;
	using namespace jucePluginEditorLib;

	int g_failures = 0;
	std::vector<pulp::platform::AlertRequest> g_alerts;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	std::unique_ptr<genericUI::pulpMessageBox::TestDialogs> installPresenter()
	{
		return std::make_unique<genericUI::pulpMessageBox::TestDialogs>([](const pulp::platform::AlertRequest& _r, const pulp::platform::AlertButtonPlan&, std::function<void(long)> _respond)
		{
			std::printf("     alert: %s | %s\n", _r.title.c_str(), _r.message.substr(0, 160).c_str());
			g_alerts.push_back(_r);
			// the device start error is left open: its OK reveals the ROM folder (the test guard would stop it)
			if (_r.title == "Device Initialization failed")
				return;
			_respond(0);
		});
	}

	bool anyAlertContains(size_t _from, const std::string& _text)
	{
		for (size_t i = _from; i < g_alerts.size(); ++i)
			if (g_alerts[i].message.find(_text) != std::string::npos || g_alerts[i].title.find(_text) != std::string::npos)
				return true;
		return false;
	}

	// runs the main thread's queue until _done or about 2 s
	void pump(const std::function<bool()>& _done)
	{
		for (int i = 0; i < 40 && !(_done && _done()); ++i)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, true);
	}

	std::string readFile(const fs::path& _p)
	{
		std::ifstream in(_p, std::ios::binary);
		std::stringstream ss;
		ss << in.rdbuf();
		return ss.str();
	}

	std::map<int, int> parameterValues(pluginLib::Controller& _c)
	{
		std::map<int, int> values;
		for (const auto& [index, list] : _c.getExposedParameters())
		{
			if (!list.empty())
				values[list.front()->getParameterIndex()] = static_cast<int>(list.front()->getUnnormalizedValue());
		}
		return values;
	}

	// marks the current document, so a rebuilt editor (a new document) is told apart from the old one even when
	// the allocator gives it the same address
	void markDocument(PluginEditorState& _state)
	{
		if (auto* e = _state.getEditor(); e && e->getDocument())
			e->getDocument()->SetAttribute("data-gate-mark", "1");
	}
	bool isMarked(PluginEditorState& _state)
	{
		auto* e = _state.getEditor();
		return e && e->getDocument() && e->getDocument()->HasAttribute("data-gate-mark");
	}

	// background colour of the document's body, as RGBA
	uint32_t bodyColour(PluginEditorState& _state)
	{
		auto* editor = _state.getEditor();
		if (!editor || !editor->getDocument())
			return 0;
		const auto c = editor->getDocument()->GetComputedValues().background_color();
		return (uint32_t(c.red) << 24) | (uint32_t(c.green) << 16) | (uint32_t(c.blue) << 8) | uint32_t(c.alpha);
	}

	Skin makeUserSkin(const std::string& _folder, const std::string& _filename)
	{
		Skin s;
		s.displayName = PluginEditorState::createSkinDisplayName(_filename);
		s.filename = _filename;
		s.folder = _folder;
		return s;
	}
}

int main()
{
	const auto root = fs::temp_directory_path() / ("pulpSkinGatesTest-" + std::to_string(::getpid()));
	fs::create_directories(root);
	setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
	{
		auto seed = createConfigPulp((root / "The Usual Suspects" / (std::string(GM_TEST_PRODUCT) + ".pulp") / "config" / (std::string(GM_TEST_PRODUCT) + ".xml")).string());
		seed->setValue("disclaimerSeen", true);
		seed->saveIfNeeded();
	}
	auto dialogs = installPresenter();

	Skin userSkin;
	fs::path userFolder;
	{
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<Processor*>(base.get());
		if (!processor)
		{
			check(false, "gmCreateProcessor gives an editor processor");
			return 1;
		}

		EditorWindowPulp window(*processor);
		auto& state = window.getState();
		const auto builtIn = state.getCurrentSkin();
		check(state.hasSkin() && builtIn.folder.empty(), "built-in skin loaded: " + builtIn.filename);

		// ---- SK-5 export, byte for byte
		{
			const auto res = state.exportSkinToFolder(builtIn, state.getUserSkinFolder());
			check(res.empty(), "SK-5 export ran" + (res.empty() ? std::string() : ": " + res));
			userFolder = PluginEditorState::getSkinSubfolder(builtIn, state.getUserSkinFolder());
			int same = 0, differ = 0;
			for (const auto& f : builtIn.files)
			{
				const auto r = processor->findResource(f);
				const auto disk = readFile(userFolder / f);
				if (r && disk == std::string(r->first, r->second))
					++same;
				else
					++differ;
			}
			check(differ == 0 && same == static_cast<int>(builtIn.files.size()), "SK-5 every exported file equals the binary data (" +
				std::to_string(same) + "/" + std::to_string(builtIn.files.size()) + ")");

			// self-control: a changed byte is seen
			const auto victim = userFolder / builtIn.files.front();
			auto bytes = readFile(victim);
			const auto r = processor->findResource(builtIn.files.front());
			bytes[0] ^= 1;
			check(r && bytes != std::string(r->first, r->second), "SK-5 control: one changed byte differs from the binary data");
		}

		// ---- SK-4 user skin with one colour changed
		const auto colourBuiltIn = bodyColour(state);
		{
			// the skin's own style sheet: the first .rcss among its files
			fs::path rcss;
			for (const auto& f : builtIn.files)
				if (rcss.empty() && fs::path(f).extension() == ".rcss")
					rcss = userFolder / f;
			check(fs::is_regular_file(rcss), "SK-4 exported RCSS present");
			std::ofstream(rcss, std::ios::app) << "\nbody { background-color: #12345678; }\n";
		}
		userSkin = makeUserSkin(userFolder.string(), builtIn.filename);

		// ---- SK-3 switch built-in -> user, in the open window
		auto& controller = processor->getController();
		const auto paramsBefore = parameterValues(controller);
		const auto partBefore = controller.getCurrentPart();
		markDocument(state);
		{
			const auto ok = state.loadSkin(userSkin);
			check(ok && state.getCurrentSkin().folder == userSkin.folder, "SK-3 switched to the user skin");
			check(state.getEditor() != nullptr && !isMarked(state), "SK-3 the editor was rebuilt");
			check(window.getSize().width > 0, "SK-3 the window is still there with a size");
			check(bodyColour(state) == 0x12345678 && colourBuiltIn != 0x12345678, "SK-4 the changed colour shows (body " +
				std::to_string(bodyColour(state)) + ")");
			check(parameterValues(controller) == paramsBefore, "SK-3 parameter values unchanged (" + std::to_string(paramsBefore.size()) + ")");
			check(controller.getCurrentPart() == partBefore, "SK-3 current part unchanged");

			// ---- SK-7 the choice is in the config
			const auto stored = state.readSkinFromConfig();
			check(stored.folder == userSkin.folder && stored.filename == userSkin.filename, "SK-7 the user skin is in the config");
		}

		// ---- SK-6 F5
		{
			auto pressF5 = [&state]
			{
				auto* doc = state.getEditor()->getDocument();
				Rml::Dictionary params;
				params["key_identifier"] = static_cast<int>(Rml::Input::KI_F5);
				doc->DispatchEvent(Rml::EventId::Keydown, params);
			};

			processor->getConfig().setValue("reloadSkinViaF5", false);
			markDocument(state);
			pressF5();
			pump({});
			check(isMarked(state), "SK-6 control: without reloadSkinViaF5, F5 does not reload");

			processor->getConfig().setValue("reloadSkinViaF5", true);
			markDocument(state);
			pressF5();
			pump([&] { return !isMarked(state); });
			check(!isMarked(state) && state.getCurrentSkin().folder == userSkin.folder, "SK-6 with reloadSkinViaF5, F5 reloads the skin");
			processor->getConfig().setValue("reloadSkinViaF5", false);
		}

		// ---- SK-3 back to the built-in skin
		{
			check(state.loadSkin(builtIn) && state.getCurrentSkin().folder.empty(), "SK-3 switched back to the built-in skin");
			check(parameterValues(controller) == paramsBefore && controller.getCurrentPart() == partBefore, "SK-3 parameters and part unchanged after both switches");
			check(state.loadSkin(userSkin), "SK-7 setup: the user skin chosen again");
		}

		// ---- SK-8 broken root RML
		{
			const auto brokenFolder = fs::path(state.getUserSkinFolder()) / "broken";
			fs::create_directories(brokenFolder);
			// a valid size, so the syntax error is what breaks it: an attribute without a value and a tag never closed
			std::ofstream(brokenFolder / "broken.rml") << "<rml>\n<head>\n<title>broken</title>\n</head>\n<body style=\"width: 400px; height: 300px;\">\n<div id=\"x\" class=>\n<span\n";
			const auto alertsBefore = g_alerts.size();
			const auto ok = state.loadSkin(makeUserSkin(brokenFolder.string() + "/", "broken.rml"));
			const auto fellBack = state.hasSkin() && state.getCurrentSkin().folder.empty();
			check(fellBack || (ok && state.getCurrentSkin().filename == "broken.rml"), std::string("SK-8 a broken skin does not crash; ") +
				(fellBack ? "fell back to the built-in skin" : "loaded as given"));
			// The original shows the RmlUi load errors in a message box ("Error loading RMLUI document"); whether it then
			// falls back depends on the product's editor (one that misses a required element throws, and the load
			// falls back with "Skin load failed"). Either alert reports the broken skin.
			std::printf("     SK-8 %s\n", fellBack ? "fell back to the built-in skin (the product's editor threw)" : "kept the broken skin (the product's editor did not throw)");
			bool reported = false;
			for (size_t i = alertsBefore; i < g_alerts.size(); ++i)
				reported |= g_alerts[i].title == "Error loading RMLUI document" || g_alerts[i].title.find("Skin load failed") != std::string::npos;
			check(reported, "SK-8 an alert reports it (Error loading RMLUI document, or Skin load failed)");
			check(state.loadSkin(userSkin), "SK-8 the user skin chosen again");
		}

		// ---- legacy JSON skin
		{
			const auto jsonFolder = fs::path(state.getUserSkinFolder()) / "legacy";
			fs::create_directories(jsonFolder);
			std::ofstream(jsonFolder / "legacy.json") << "{ \"root\": {} }\n";
			const auto alertsBefore = g_alerts.size();
			state.loadSkin(makeUserSkin(jsonFolder.string() + "/", "legacy.json"));
			check(anyAlertContains(alertsBefore, "open it once in the original"), "JSON a legacy skin alerts with the open-in-original text");
			check(state.hasSkin() && state.getCurrentSkin().folder.empty(), "JSON it falls back to the built-in skin");
			check(state.loadSkin(userSkin), "JSON the user skin chosen again");
		}

		processor->getConfig().saveIfNeeded();
	}

	// ---- SK-7 a new processor opens with the chosen skin
	{
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<Processor*>(base.get());
		EditorWindowPulp window(*processor);
		check(window.getState().getCurrentSkin().folder == userSkin.folder, "SK-7 a new processor opens the user skin");

		// ---- SK-4 folder deleted: the next load falls back, with an alert
		fs::remove_all(userFolder);
		const auto alertsBefore = g_alerts.size();
		window.getState().loadDefaultSkin();
		check(window.getState().hasSkin() && window.getState().getCurrentSkin().folder.empty(), "SK-4 with the folder gone the default skin loads");
		check(g_alerts.size() > alertsBefore, "SK-4 an alert reports the missing skin");
	}

	dialogs.reset();
	std::error_code ec;
	fs::remove_all(root, ec);
	std::printf("%s\n", g_failures ? "FAILED" : "all ok");
	return g_failures ? 1 : 0;
}
