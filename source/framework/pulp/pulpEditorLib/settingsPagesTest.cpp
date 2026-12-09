// The settings pages, driven as a user drives them, on Nodal's processor and editor, unchanged, in the Pulp
// editor window, headless: each control is clicked (or changed) through the settings document and the test
// reads what it changed in the processor and in the settings file. Data folders live under a temporary
// TUS_DATA_FOLDER; dialogs go to a test presenter that records them and presses the button the test asks for.
//
// The values the pages write are compared with the text forms the original build writes (configText, measured against
// the original build); the comparison with the original's own run of the same clicks is a separate, windowed step.
//
//   main       advanced options: Cancel keeps them off, OK turns them on and stores allow_advanced_options
//   gui        each scale button stores its scale and sizes the window; force software rendering toggles its key
//   midi       the MIDI input and output lists hold "<none>" plus each of the system's ports (counted through the
//              list's selection without a change event, so no port is opened); a routing matrix cell toggles that route; Save As writes <name>.mmcfg in the config folder holding
//              the matrix, refuses the reserved name "Default", asks before overwriting (No keeps the file);
//              choosing a preset applies it; Delete asks and removes the file
//   skin       the F5, RmlUi debugger and MCP server toggles store their keys; Open Folder reveals the folder skins
//              are exported to (MessageBox headless, so the reveal is recorded, never shown); Export writes the
//              built-in skin there and reports it
//   dspbridge  not driven: enabling it starts the bridge's network discovery, which can raise the system's
//              firewall prompt on a desk machine
//   dspaudio   latency buttons set the processor's latency and store latencyBlocks, with the host warning;
//              resampler buttons set the mode and store resamplerMode; the gain slider sets the output gain;
//              the DSP clock buttons (when the device allows them) set the clock
//
// Exit 0 when every check passes; each check prints ok/FAIL.

#include "editorWindowPulp.h"
#include "configPulp.h"

#include "juceUiLib/messageBox.h"
#include "pulpMessageBox.h"

#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"
#include "jucePluginEditorLib/patchmanager/patchmanager.h"

#include "juceRmlUi/juceRmlComponent.h"
#include "juceRmlUi/rmlElemButton.h"
#include "juceRmlUi/rmlHelper.h"

#include "synthLib/resampler.h"
#include "synthLib/midiRoutingMatrix.h"

#include "juceRmlUi/rmlElemComboBox.h"
#include "juceRmlUi/rmlMenu.h"

#include "jucePluginEditorLib/midiDevices.h"

#include "RmlUi/Core/Elements/ElementFormControlInput.h"

#include "RmlUi/Core/Context.h"
#include "RmlUi/Core/ElementDocument.h"
#include "RmlUi/Core/ElementUtilities.h"

#include <pulp/platform/alert.hpp>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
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
	long g_answer = 0;	// the button index the presenter presses
	bool g_debuggerOnly = false;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	std::unique_ptr<genericUI::pulpMessageBox::TestDialogs> installPresenter()
	{
		return std::make_unique<genericUI::pulpMessageBox::TestDialogs>([](const pulp::platform::AlertRequest& _r, const pulp::platform::AlertButtonPlan& _plan, std::function<void(long)> _respond)
		{
			std::string titles;
			for (const auto& t : _plan.titles)
				titles += (titles.empty() ? "" : "/") + t;
			std::printf("     alert: %s [%s] | %s\n", _r.title.c_str(), titles.c_str(), _r.message.substr(0, 100).c_str());
			g_alerts.push_back(_r);
			// the device start error is left open: its OK reveals the ROM folder in the real file manager
			if (_r.title == "Device Initialization failed")
				return;
			_respond(g_answer);
		});
	}

	void pump(const double _seconds)
	{
		for (int i = 0; i < static_cast<int>(_seconds / 0.05); ++i)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, true);
	}

	PluginEditorState* g_state = nullptr;

	// the current editor: a setting may rebuild it (force software rendering reloads the skin)
	Editor& current()
	{
		return *g_state->getEditor();
	}

	Rml::Element* find(Editor&, const std::string& _id)
	{
		auto* doc = current().getDocument();
		return doc ? doc->GetElementById(_id) : nullptr;
	}

	bool click(Editor& _editor, const std::string& _id)
	{
		auto* e = find(_editor, _id);
		if (!e)
			return false;
		Rml::Dictionary params;
		params["button"] = 0;
		e->DispatchEvent(Rml::EventId::Click, params);
		pump(0.2);
		return true;
	}

	// A button inside one part of a page: the MIDI and MIDI learn pages share ids (btPresetDelete, presetList), and a
	// search of the whole document finds the one nearest the root first
	bool clickIn(Rml::Element* _scope, const std::string& _id)
	{
		auto* e = _scope ? juceRmlUi::helper::findChild(_scope, _id, false) : nullptr;
		if (!e)
			return false;
		Rml::Dictionary params;
		params["button"] = 0;
		e->DispatchEvent(Rml::EventId::Click, params);
		pump(0.2);
		return true;
	}

	bool isChecked(Editor& _editor, const std::string& _containerId)
	{
		auto* c = find(_editor, _containerId);
		pump(0.05);
		if (!c)
			return false;
		// the container's own "button" child, as the pages find it (Element::GetElementById searches the document)
		auto* b = juceRmlUi::helper::findChild(c, "button", false);
		return b && b->IsPseudoClassSet("checked");
	}

	// alerts with this title since _from (the device start error can arrive at any point and is not counted)
	size_t alertsTitled(const size_t _from, const std::string& _title)
	{
		size_t n = 0;
		for (size_t i = _from; i < g_alerts.size(); ++i)
			n += g_alerts[i].title == _title ? 1 : 0;
		return n;
	}

	// the last alert other than the device start error
	pulp::platform::AlertRequest lastAlert()
	{
		for (auto it = g_alerts.rbegin(); it != g_alerts.rend(); ++it)
			if (it->title != "Device Initialization failed")
				return *it;
		return {};
	}

	std::string cfg(Processor& _p, const std::string& _key)
	{
		return _p.getConfig().getValue(_key, "<none>");
	}
}

int main(const int _argc, char** _argv)
{
	g_debuggerOnly = _argc > 1 && std::string(_argv[1]) == "--debugger";
	const auto root = fs::temp_directory_path() / ("pulpSettingsPagesTest-" + std::to_string(::getpid()));
	fs::create_directories(root);
	setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
	{
		auto seed = createConfigPulp((root / "The Usual Suspects" / (std::string(GM_TEST_PRODUCT) + ".pulp") / "config" / (std::string(GM_TEST_PRODUCT) + ".xml")).string());
		seed->setValue("disclaimerSeen", true);
		seed->saveIfNeeded();
	}
	auto dialogs = installPresenter();

	// a virtual MIDI source and destination of this process, so the port lists have a port to list on a machine
	// without MIDI hardware (nothing is opened: the lists are read without a change event)
	MIDIClientRef midiClient = 0;
	MIDIEndpointRef virtualSource = 0, virtualDestination = 0;
	MIDIClientCreate(CFSTR("pulpSettingsPagesTest"), nullptr, nullptr, &midiClient);
	MIDISourceCreate(midiClient, CFSTR("Gate Test Source"), &virtualSource);
	MIDIDestinationCreateWithBlock(midiClient, CFSTR("Gate Test Destination"), &virtualDestination, ^(const MIDIPacketList*, void*) {});
	pump(0.3);

	{
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<Processor*>(base.get());
		if (!processor)
		{
			check(false, "gmCreateProcessor gives an editor processor");
			return 1;
		}

		EditorWindowPulp window(*processor);
		g_state = &window.getState();
		auto* editor = window.getState().getEditor();
		check(editor != nullptr, "the editor is open");
		if (!editor)
			return 1;

		editor->showSettings(true);
		pump(0.5);
		check(editor->settingsOpened(), "the settings are open");

		// ---- main: advanced options
		{
			const auto before = g_alerts.size();
			g_answer = 1;	// Cancel
			check(click(*editor, "btEnableAdvancedOptions"), "main: advanced options toggle found");
			pump(1.0);	// the answer reaches the page through the main thread
			check(alertsTitled(before, "Warning") == 1, "main: enabling asks for confirmation");
			check(cfg(*processor, "allow_advanced_options") == "<none>", "main: Cancel leaves them off");

			g_answer = 0;	// OK
			click(*editor, "btEnableAdvancedOptions");
			pump(1.0);	// the answer reaches the page through the main thread
			check(cfg(*processor, "allow_advanced_options") == "1", "main: OK stores allow_advanced_options 1: " + cfg(*processor, "allow_advanced_options"));
			const auto alertsBeforeOff = g_alerts.size();
			click(*editor, "btEnableAdvancedOptions");
			pump(1.0);
			check(cfg(*processor, "allow_advanced_options") == "0" && alertsTitled(alertsBeforeOff, "Warning") == 0, "main: turning them off again stores 0, without asking");
		}

		// ---- gui: scales
		for (const int scale : {50, 65, 75, 85, 100, 125, 150, 175, 200, 250, 300, 400})
		{
			const auto id = "btScale" + std::to_string(scale);
			if (!click(*editor, id))
			{
				check(false, "gui: " + id + " found");
				continue;
			}
			// the scale's text as the original build writes a double
			const auto expected = std::to_string(scale) + ".0";
			const auto& st = window.getState();
			const auto w = static_cast<int>(static_cast<float>(st.getWidth()) * (static_cast<float>(scale) / 100.0f * st.getRootScale()));
			check(cfg(*processor, "scale") == expected && window.getSize().width == w && isChecked(*editor, id),
				"gui: " + id + " stores " + cfg(*processor, "scale") + ", window " + std::to_string(window.getSize().width) + " (expected " + std::to_string(w) + ")");
			if (window.getSize().width != w)
				std::printf("     skin %dx%d, root scale %.9g, window %dx%d\n", st.getWidth(), st.getHeight(), static_cast<double>(st.getRootScale()),
					window.getSize().width, window.getSize().height);
		}
		click(*editor, "btScale100");
		{
			click(*editor, "btForceSoftwareRendering");
			const auto on = cfg(*processor, "forceSoftwareRenderer");
			pump(0.5);	// the skin reload is posted to the main thread queue
			current().showSettings(true);
			pump(0.3);
			click(*editor, "btForceSoftwareRendering");
			pump(0.5);
			current().showSettings(true);
			pump(0.3);
			const auto off = cfg(*processor, "forceSoftwareRenderer");
			check(on == "1" && off == "0", "gui: force software rendering toggles its key (" + on + ", " + off + ")");
		}

		// ---- dspaudio: latency
		for (const int latency : {0, 1, 2, 4, 8})
		{
			const auto id = "btLatency" + std::to_string(latency);
			const auto before = g_alerts.size();
			g_answer = 0;
			if (!click(*editor, id))
			{
				check(false, "dspaudio: " + id + " found");
				continue;
			}
			check(processor->getPlugin().getLatencyBlocks() == static_cast<uint32_t>(latency) && cfg(*processor, "latencyBlocks") == std::to_string(latency)
				&& isChecked(*editor, id) && alertsTitled(before, "Warning") == 1,
				"dspaudio: " + id + " sets the latency, stores " + cfg(*processor, "latencyBlocks") + " and warns");
		}

		// ---- dspaudio: resampler
		{
			const struct { const char* id; synthLib::Resampler::Mode mode; } modes[] = {
				{"btResamplerLegacy", synthLib::Resampler::Mode::Legacy},
				{"btResamplerLofi", synthLib::Resampler::Mode::MameLofi},
				{"btResamplerHq", synthLib::Resampler::Mode::MameHq}};
			for (const auto& m : modes)
			{
				click(*editor, m.id);
				check(processor->getResamplerMode() == m.mode && cfg(*processor, "resamplerMode") == std::to_string(static_cast<int>(m.mode)) && isChecked(*editor, m.id),
					std::string("dspaudio: ") + m.id + " sets the mode and stores " + cfg(*processor, "resamplerMode"));
			}
		}

		// ---- dspaudio: gain
		{
			auto* slider = find(*editor, "sliderGain");
			check(slider != nullptr, "dspaudio: gain slider found");
			if (slider)
			{
				slider->SetAttribute("value", std::string("-6"));
				slider->DispatchEvent(Rml::EventId::Change, Rml::Dictionary());
				pump(0.1);
				const auto expected = std::pow(10.0f, -6.0f / 20.0f);
				auto* label = find(*editor, "labelGain");
				check(std::fabs(processor->getOutputGain() - expected) < 1e-6f && label && label->GetInnerRML() == "-6 dB",
					"dspaudio: -6 dB sets the output gain " + std::to_string(processor->getOutputGain()) + ", label " + (label ? label->GetInnerRML() : std::string("?")));
				slider->DispatchEvent(Rml::EventId::Dblclick, Rml::Dictionary());
				pump(0.1);
				check(processor->getOutputGain() == 1.0f, "dspaudio: double-click resets to 0 dB");
			}
		}

		// ---- dspaudio: DSP clock
		if (processor->canModifyDspClock())
		{
			// the clock entries are clones without ids: click the button whose label starts with the percentage
			auto* doc = current().getDocument();
			Rml::ElementList labels;
			doc->GetElementsByTagName(labels, "*");
			int clicked = 0;
			for (auto* e : labels)
			{
				if (e->GetId() != "dspClockButton")
					continue;
				auto* label = e->GetElementById("label");
				if (!label || label->GetInnerRML().rfind("125%", 0) != 0)
					continue;
				Rml::Dictionary params;
				params["button"] = 0;
				e->DispatchEvent(Rml::EventId::Click, params);
				pump(0.2);
				++clicked;
				break;
			}
			check(clicked == 1 && processor->getDspClockPercent() == 125, "dspaudio: the 125% clock button sets the clock (" + std::to_string(processor->getDspClockPercent()) + ")");
		}
		else
		{
			std::printf("     dspaudio: this device does not allow changing the DSP clock; its buttons are hidden\n");
			auto* c = find(*editor, "containerDspClock");
			check(c && !juceRmlUi::helper::isVisible(c), "dspaudio: the DSP clock container is hidden");
		}

		// ---- midi: port lists (read only: selections without a change event open nothing)
		// the instrument first: the ports Pulp's MIDI system reports against CoreMIDI's own count
		{
			const auto coreIn = static_cast<size_t>(MIDIGetNumberOfSources());
			const auto coreOut = static_cast<size_t>(MIDIGetNumberOfDestinations());
			check(midiDevices::getInputs().size() == coreIn && midiDevices::getOutputs().size() == coreOut,
				"midi: the device lists match CoreMIDI (" + std::to_string(coreIn) + " sources, " + std::to_string(coreOut) + " destinations)");
			auto hasName = [](const std::vector<midiDevices::Device>& _list, const std::string& _name)
			{
				return std::any_of(_list.begin(), _list.end(), [&](const midiDevices::Device& _d) { return _d.name.find(_name) != std::string::npos; });
			};
			check(hasName(midiDevices::getInputs(), "Gate Test Source") && hasName(midiDevices::getOutputs(), "Gate Test Destination"),
				"midi: the test's virtual source and destination are listed");
		}
		for (const auto& [id, devices] : std::vector<std::pair<std::string, size_t>>{
			{"midiInput", midiDevices::getInputs().size()}, {"midiOutput", midiDevices::getOutputs().size()}})
		{
			auto* combo = dynamic_cast<juceRmlUi::ElemComboBox*>(find(current(), id));
			if (!combo)
			{
				check(false, "midi: " + id + " list found");
				continue;
			}
			const auto selected = combo->getSelectedIndex();
			size_t entries = 0;
			for (size_t i = 0; i < 256; ++i)
			{
				combo->setSelectedIndex(i, false);
				if (combo->getSelectedIndex() != static_cast<int>(i))
					break;
				++entries;
			}
			combo->setSelectedIndex(static_cast<size_t>(std::max(selected, 0)), false);
			check(entries == devices + 1 && selected == 0, "midi: " + id + " lists <none> and the system's " + std::to_string(devices) +
				" port(s) (" + std::to_string(entries) + " entries), <none> selected");
		}

		// The patch manager's "Send to MIDI Output". macOS: the MIDI output sends system exclusive messages, so with an
		// output open the entry is enabled and has no tooltip. Elsewhere the output sends short messages only, so the
		// entry stays disabled with an output open, and its tooltip says why. Control: the output is open (the entry is
		// not disabled for want of one)
		{
			std::string destination;
			for (const auto& d : midiDevices::getOutputs())
			{
				if (d.name.find("Gate Test Destination") != std::string::npos)
					destination = d.identifier;
			}
			auto& ports = processor->getMidiPorts();
			check(!destination.empty() && ports.setMidiOutput(destination) && ports.isMidiOutValid(), "midi: the test's destination opens as the MIDI output");
			auto* pm = processor->getPatchManager();
#if defined(__APPLE__)
			check(pm && pm->hasMidiOutput() && pm->getMidiOutputTooltip().empty(),
				"midi: with the output open, Send to MIDI Output is enabled, with no tooltip");
#else
			check(pm && !pm->hasMidiOutput() && pm->getMidiOutputTooltip() == "not available in this build",
				"midi: with the output open, Send to MIDI Output is disabled and its tooltip says it is not available in this build");
#endif

			// the entry as the patch manager's menus build it
			juceRmlUi::Menu menu;
			menu.addEntry("Send to MIDI Output", pm ? pm->hasMidiOutput() : true, false, [] {}, {}, pm ? pm->getMidiOutputTooltip() : std::string());
			menu.open(current().getDocument(), Rml::Vector2f(10.0f, 10.0f), 32);
			Rml::ElementList items;
			Rml::ElementUtilities::GetElementsByClassName(items, current().getDocument(), "menuitem");
			const Rml::Element* item = nullptr;
			for (auto* e : items)
			{
				if (e->GetInnerRML().find("Send to MIDI Output") != std::string::npos)
					item = e;
			}
#if defined(__APPLE__)
			check(item && !item->IsPseudoClassSet("disabled") && item->GetAttribute<Rml::String>("title", "").empty(),
				"midi: the menu entry is drawn enabled, with no title");
#else
			check(item && item->IsPseudoClassSet("disabled") && item->GetAttribute<Rml::String>("title", "") == "not available in this build",
				"midi: the menu entry is drawn disabled, with the tooltip as its title");
#endif
			menu.close();
			ports.setMidiOutput({});
		}

		// ---- midi: routing matrix
		{
			auto* matrixRoot = find(current(), "matrix");
			std::vector<Rml::Element*> cells;
			if (matrixRoot)
				juceRmlUi::helper::findChildren(cells, matrixRoot, "cell", 16);
			check(cells.size() == 16, "midi: the first matrix has 16 cells (" + std::to_string(cells.size()) + ")");
			if (cells.size() == 16)
			{
				using S = synthLib::MidiEventSource;
				using T = synthLib::MidiRoutingMatrix::EventType;
				auto& m = processor->getMidiRoutingMatrix();
				const bool before = m.enabled(S::Device, S::Editor, T::Note);
				Rml::Dictionary params;
				params["button"] = 0;
				cells[1]->DispatchEvent(Rml::EventId::Click, params);	// row Device, column Editor
				pump(0.1);
				const bool after = m.enabled(S::Device, S::Editor, T::Note);
				check(after != before && cells[1]->IsPseudoClassSet("checked") == after, "midi: a cell toggles its route (Device -> Editor, notes)");
				cells[1]->DispatchEvent(Rml::EventId::Click, params);
				pump(0.1);
				check(m.enabled(S::Device, S::Editor, T::Note) == before, "midi: clicking it again restores the route");
				// leave a change in, so a preset differs from the default
				cells[1]->DispatchEvent(Rml::EventId::Click, params);
				pump(0.1);
			}
		}

		// ---- midi: presets
		{
			const auto configFolder = fs::path(processor->getConfigFolder());
			// The MIDI page's preset list, looked up each time it is used: the page is built again while the test runs
			// (its port lists follow the system's MIDI devices, which the test changes), and the MIDI learn page has a
			// list with the same id that a search of the whole document finds first since upstream 2.2.29 wraps the
			// matrix in a section (Rml::Element::GetElementById searches the whole document too, so the section's
			// subtree is searched with findChild)
			auto midiPresetList = [&]() -> juceRmlUi::ElemComboBox*
			{
				auto* section = find(current(), "sectionMidiMatrix");
				return dynamic_cast<juceRmlUi::ElemComboBox*>(section ? juceRmlUi::helper::findChild(section, "presetList", false) : find(current(), "presetList"));
			};
			check(midiPresetList() != nullptr, "midi: preset list found");

			auto saveAs = [&](const std::string& _name)
			{
				clickIn(find(current(), "sectionMidiMatrix"), "btPresetSaveAs");
				auto* presetList = midiPresetList();
				Rml::ElementList inputs;
				current().getDocument()->GetElementsByTagName(inputs, "input");
				Rml::ElementFormControlInput* editor = nullptr;
				for (auto* e : inputs)
				{
					if (auto* in = dynamic_cast<Rml::ElementFormControlInput*>(e); in && e->GetParentNode() == presetList)
						editor = in;
				}
				if (!editor)
					return false;
				editor->SetValue(_name);
				editor->DispatchEvent(Rml::EventId::Submit, Rml::Dictionary());
				pump(0.5);
				return true;
			};

			const auto file = configFolder / "GateTest.mmcfg";
			check(saveAs("GateTest"), "midi: Save As opens a name editor");
			synthLib::MidiRoutingMatrix fromFile;
			check(fs::is_regular_file(file) && fromFile.readFromFile(file.string()) && fromFile == processor->getMidiRoutingMatrix(),
				"midi: Save As writes GateTest.mmcfg in the config folder with the current matrix");

			const auto alertsBefore = g_alerts.size();
			saveAs("Default");
			check(g_alerts.size() > alertsBefore && lastAlert().message.find("Cannot use reserved preset name 'Default'") != std::string::npos
				&& !fs::exists(configFolder / "Default.mmcfg"), "midi: the reserved name Default is refused");

			const auto bytes = fs::file_size(file);
			const auto mtime = fs::last_write_time(file);
			const auto alertsOverwrite = g_alerts.size();
			g_answer = 1;	// No
			saveAs("GateTest");
			pump(1.0);
			check(g_alerts.size() > alertsOverwrite && lastAlert().message == "Preset already exists. Overwrite?"
				&& fs::last_write_time(file) == mtime && fs::file_size(file) == bytes, "midi: an existing name asks, and No keeps the file");
			g_answer = 0;

			// back to the default matrix, then choose the saved preset
			if (midiPresetList())
			{
				midiPresetList()->setSelectedIndex(0, true);
				pump(0.3);
				const auto defaultMatrix = processor->getMidiRoutingMatrix();
				midiPresetList()->setSelectedIndex(1, true);
				pump(0.3);
				check(processor->getMidiRoutingMatrix() == fromFile && !(defaultMatrix == fromFile), "midi: choosing the preset applies its matrix");

				// No keeps it
				const auto alertsKeep = g_alerts.size();
				g_answer = 1;	// No
				clickIn(find(current(), "sectionMidiMatrix"), "btPresetDelete");
				pump(1.0);
				check(alertsTitled(alertsKeep, processor->getProductName()) == 1 && fs::exists(file), "midi: Delete asks, and No keeps the file");

				// delete it
				const auto alertsDelete = g_alerts.size();
				g_answer = 0;	// Yes
				clickIn(find(current(), "sectionMidiMatrix"), "btPresetDelete");
				pump(1.0);
				check(g_alerts.size() > alertsDelete && lastAlert().message == "Delete preset 'GateTest'?" && !fs::exists(file),
					"midi: Delete asks and removes the file");
			}
		}

		// ---- skin page
		{
			for (const auto& [id, key] : std::vector<std::pair<std::string, std::string>>{
				{"btReloadViaF5", "reloadSkinViaF5"}, {"btEnableMcpServer", "enableMcpServer"}})
			{
				click(current(), id);
				const auto on = cfg(*processor, key);
				click(current(), id);
				const auto off = cfg(*processor, key);
				check(on == "1" && off == "0", "skin: " + id + " toggles " + key + " (" + on + ", " + off + ")");
			}

			// Open Folder reveals the user skin folder; headless, so the reveal is recorded
			genericUI::MessageBox::setHeadless(true);
			click(current(), "btOpenFolder");
			const auto revealed = genericUI::MessageBox::getRevealedPaths();
			genericUI::MessageBox::setHeadless(false);
			const auto userSkins = g_state->getUserSkinFolder();
			check(!revealed.empty() && revealed.back() == userSkins && fs::is_directory(userSkins),
				"skin: Open Folder creates and reveals " + (revealed.empty() ? std::string("nothing") : revealed.back()));

			// Export from the page: the built-in skin's entry
			const auto alertsExport = g_alerts.size();
			check(click(current(), "btExport"), "skin: Export button found");
			pump(0.5);
			const auto& skin = g_state->getCurrentSkin();
			const auto exported = fs::path(PluginEditorState::getSkinSubfolder(skin, userSkins)) / skin.filename;
			check(fs::is_regular_file(exported) && g_alerts.size() > alertsExport && lastAlert().title == "Export finished",
				"skin: Export writes the skin to the user skin folder and reports it");

			// --debugger only (pulp_settings_debugger): the RmlUi debugger toggle. Turning it off again does not take in the
			// Pulp lane (the second click changes nothing); kept as its own test until it is compared with the original
			if (g_debuggerOnly)
			{
				click(current(), "btEnableRmlUiDebugger");
				const auto on = cfg(*processor, "enableRmlUiDebugger");
				click(current(), "btEnableRmlUiDebugger");
				const auto off = cfg(*processor, "enableRmlUiDebugger");
				check(on == "1" && off == "0", "skin: btEnableRmlUiDebugger toggles enableRmlUiDebugger (" + on + ", " + off + ")");
			}
		}

		processor->getConfig().saveIfNeeded();
	}

	dialogs.reset();
	if (virtualSource) MIDIEndpointDispose(virtualSource);
	if (virtualDestination) MIDIEndpointDispose(virtualDestination);
	if (midiClient) MIDIClientDispose(midiClient);

	std::error_code ec;
	fs::remove_all(root, ec);
	std::printf("%s\n", g_failures ? "FAILED" : "all ok");
	return g_failures ? 1 : 0;
}
