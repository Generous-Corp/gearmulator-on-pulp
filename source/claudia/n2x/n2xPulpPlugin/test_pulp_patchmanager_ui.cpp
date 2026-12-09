// The P0 baseline patch manager UI (pulp_patchmanager_ui) driven headlessly on
// the real tus_patchmanager template, over the upstream PatchManager built
// without framework, with synthetic input through the same RmlUi context the plug-in
// uses. Each check names the spec section (patch-manager-behavior-spec.md) it
// covers.

#include "nodal_rml_backend_view.hpp"

#include "clipboard_patches.h"
#include "patchmanager_ui_rml.h"

#include "jucePluginLib/patchmanager/patchmanager.h"
#include "n2xJucePlugin/n2xPatchDbLogic.h"
#include "n2xLib/n2xmiditypes.h"
#include "n2xLib/n2xstate.h"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Input.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>

using namespace pulp_importer_native_nodal;
namespace fs = std::filesystem;
using namespace pluginLib::patchDB;

namespace
{
	int g_failures = 0;
#define CHECK(_cond) do { if(!(_cond)) { std::cerr << "FAIL " << __LINE__ << ": " #_cond "\n"; ++g_failures; } } while(0)
#define CHECK_EQ(_a, _b) do { const auto _va = (_a); const auto _vb = (_b); if(!(_va == _vb)) { std::cerr << "FAIL " << __LINE__ << ": " #_a " == " #_b "\n  got: " << _va << "\n  exp: " << _vb << "\n"; ++g_failures; } } while(0)

	class FakeAccess final : public NodalRmlHostAccess
	{
	public:
		std::optional<NodalProductModelSnapshot> rml_snapshot() const override { return NodalProductModelSnapshot{}; }
		NodalStoreSelectionState::Snapshot rml_selection() const override { return {}; }
		bool rml_write_lfo2_dest(int) override { return false; }
		bool rml_select_row(uint32_t, bool) override { ++legacyRows; return false; }
		bool rml_step_preset(bool) override { return false; }
		std::optional<NodalRmlMidiNote> rml_poll_midi_note() override { return std::nullopt; }
		void rml_deselect() override {}
		int legacyRows = 0;
	};

	class TestPatchManager final : public pluginLib::patchManager::PatchManager
	{
	public:
		explicit TestPatchManager(const std::string& _dir) : PatchManager(_dir)
		{
			setTagTypeName(TagType::Category, "Category");
			setTagTypeName(TagType::Tag, "Tag");
			setTagTypeName(TagType::Favourites, "Favourite");
			setTagTypeName(TagType::CustomA, "Patch Type");
			startLoaderThread();
		}
		~TestPatchManager() override { shutdown(); stopLoaderThread(); }

		uint32_t getCurrentPart() const override { return part; }
		bool activatePatch(const PatchPtr& _patch, const uint32_t _part) override
		{
			activated.emplace_back(_part, _patch->getName());
			return true;
		}
		bool requestPatchForPart(Data&, uint32_t, uint64_t) override { return false; }
		bool loadRomData(DataList&, uint32_t, uint32_t) override { return false; }
		PatchPtr initializePatch(Data&& _sysex, const std::string& _name) override
		{
			return n2xJucePlugin::patchDbLogic::initializePatch(std::move(_sysex), _name);
		}
		Data applyModifications(const PatchPtr& _p, const pluginLib::FileType& _t, pluginLib::ExportType _e) const override
		{
			return n2xJucePlugin::patchDbLogic::applyModifications(_p, _t, _e);
		}

		uint32_t part = 0;
		std::vector<std::pair<uint32_t, std::string>> activated;
	};

	class Host final : public pulpPatchManagerUi::PatchManagerUiRml::Host
	{
	public:
		int getConfigInt(const std::string& _k, const int _d) const override { const auto it = config.find(_k); return it == config.end() ? _d : it->second; }
		void setConfigInt(const std::string& _k, const int _v) override { config[_k] = _v; }
		void showMenu(pulpPatchManagerUi::PatchManagerUiRml::Menu&& _m, const Rml::Event&) override { lastMenu = std::move(_m); ++menus; }
		std::map<std::string, int> config;
		pulpPatchManagerUi::PatchManagerUiRml::Menu lastMenu;
		int menus = 0;
	};

	std::string readFile(const fs::path& _p)
	{
		std::ifstream f(_p, std::ios::binary);
		return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
	}

	void writeAll(const fs::path& _p, const std::vector<uint8_t>& _d)
	{
		fs::create_directories(_p.parent_path());
		std::ofstream f(_p, std::ios::binary);
		f.write(reinterpret_cast<const char*>(_d.data()), static_cast<std::streamsize>(_d.size()));
	}

	std::vector<uint8_t> single(const uint8_t _program, const uint8_t _voiceMode, const char* _name)
	{
		n2x::State::SingleDump d{};
		n2x::State::createDefaultSingle(d, _program, n2x::SysexByte::SingleDumpBankA);
		n2x::State::changeSingleParameter(d, n2x::SingleParam::VoiceMode, _voiceMode);
		std::vector<uint8_t> out(d.begin(), d.begin() + n2x::g_singleDumpSize);
		out.pop_back();
		std::string n(_name);
		n.resize(n2x::g_nameLength, ' ');
		out.insert(out.end(), n.begin(), n.end());
		out.push_back(0xf7);
		return out;
	}

	// what the trees show: the visible nodes in document order, "name(count)" as the original's DOM text reads
	std::vector<std::string> visibleNodes(Rml::Element* _tree)
	{
		std::vector<std::string> out;
		for (int i = 0; i < _tree->GetNumChildren(); ++i)
		{
			auto* n = _tree->GetChild(i);
			if (n->GetTagName() != "treenode" || n->GetAttribute<Rml::String>("data-pm", "") != "1")
				continue;
			if (n->GetProperty<Rml::Style::Display>("display") == Rml::Style::Display::None)
				continue;
			const auto* name = pulpPatchManagerUi::rml::helper::findChild(n, "name");
			const auto* count = pulpPatchManagerUi::rml::helper::findChild(n, "count");
			std::string s = name ? name->GetInnerRML() : "";
			if (count)
			{
				auto c = count->GetInnerRML();
				if (!c.empty() && c[0] == ' ')
					c = c.substr(1);
				s += c;
			}
			out.push_back(s);
		}
		return out;
	}

	std::string join(const std::vector<std::string>& _v)
	{
		std::string r;
		for (const auto& s : _v)
			r += (r.empty() ? "" : " | ") + s;
		return r;
	}

	Rml::Element* findNode(Rml::Element* _tree, const std::string& _prefix)
	{
		for (int i = 0; i < _tree->GetNumChildren(); ++i)
		{
			auto* n = _tree->GetChild(i);
			if (n->GetTagName() != "treenode" || n->GetAttribute<Rml::String>("data-pm", "") != "1")
				continue;
			const auto* name = pulpPatchManagerUi::rml::helper::findChild(n, "name");
			if (name && name->GetInnerRML().rfind(_prefix, 0) == 0)
				return n;
		}
		return nullptr;
	}

	std::vector<Rml::Element*> rows(Rml::Element* _list)
	{
		std::vector<Rml::Element*> out;
		for (int i = 0; i < _list->GetNumChildren(); ++i)
		{
			auto* r = _list->GetChild(i);
			if (r->GetTagName() == "listentry" && r->GetAttribute<Rml::String>("data-pm", "") == "1")
				out.push_back(r);
		}
		return out;
	}

	std::string rowName(Rml::Element* _row)
	{
		const auto* n = pulpPatchManagerUi::rml::helper::findChild(_row, "name");
		return n ? n->GetInnerRML() : "";
	}

}

int main(int _argc, char** _argv)
{
	using namespace pulp::view::rmlui;

	fs::path scratch;
	fs::path pluginData;
	for (int i = 1; i + 1 < _argc; ++i)
	{
		if (std::string(_argv[i]) == "--scratch") scratch = _argv[i + 1];
		if (std::string(_argv[i]) == "--plugin-data") pluginData = _argv[i + 1];
	}
	if (scratch.empty() || pluginData.empty())
	{
		std::cerr << "usage: " << _argv[0] << " --scratch <dir> --plugin-data <gearmulator jucePluginData dir>\n";
		return 2;
	}

	fs::remove_all(scratch);
	const auto presets = scratch / "presets";
	{
		std::vector<uint8_t> bank;
		const char* names[] = {"Zeta Pad", "Alpha Bass", "Mono Lead", "Poly Keys", "Echo Pluck", "Beta Brass"};
		const uint8_t modes[] = {2, 0, 0, 2, 1, 2};
		for (uint8_t i = 0; i < 6; ++i)
		{
			const auto s = single(i, modes[i], names[i]);
			bank.insert(bank.end(), s.begin(), s.end());
		}
		writeAll(presets / "bankA.syx", bank);
		writeAll(presets / "sub" / "one.syx", single(0, 2, "Sub One"));
	}

	Headless headless;
	for (const auto* f : {"tus_patchmanager.rml", "tus_patchmanager.rcss", "tus_default.rcss", "tus_colorpicker.rml", "tus_colorpicker.rcss",
		"pm-add.png", "pm-add-folder.png", "pm-dot.png"})
		headless.add_asset(f, readFile(pluginData / f));
	headless.add_asset("Roboto.ttf", readFile(pluginData / "Roboto-VariableFont_wdth_wght.ttf"));
	headless.add_asset("pm.rml",
		"<rml><head>"
		"<link type='text/rcss' href='tus_default.rcss'/>"
		"<link type='text/rcss' href='tus_colorpicker.rcss'/>"
		"<link type='text/template' href='tus_patchmanager.rml'/>"
		"<style>body{font-family:Roboto;font-size:12px;width:1100px;height:420px;} "
		"#patchmanager{width:1100px;height:420px;} treenode{display:block;height:16px;} listentry{display:block;height:16px;}</style>"
		"</head><body><div id='container-patchmanager' style='position:absolute;left:0;top:0;width:1100px;height:420px;display:flex;'>"
		"<template src='patchmanager'/></div></body></rml>");

	FakeAccess access;
	NodalRmlBackendView view(headless, headless, headless, nullptr, access);
	if (view.open(1100, 420) != Status::ok)
	{
		std::cerr << "open failed\n";
		return 1;
	}
	view.load_font_face("Roboto.ttf", "Roboto");
	if (view.load_document("pm.rml") != Status::ok)
	{
		std::cerr << "document failed\n";
		return 1;
	}

	auto* context = Rml::GetContext(0);
	auto* document = context->GetDocument(context->GetNumDocuments() - 1);
	auto* root = document->GetElementById("patchmanager");
	CHECK(root != nullptr);
	if (!root)
		return 1;

	auto* treeDs = document->GetElementById("pm-tree-datasources");
	auto* treeTags = document->GetElementById("pm-tree-tags");
	auto* list = document->GetElementById("pm-list");

	TestPatchManager pm((scratch / "patchmanager").string());
	Host host;
	pulpPatchManagerUi::DataModel model;

	using GT = pulpPatchManagerUi::GroupType;
	pulpPatchManagerUi::PatchManagerUiRml::Config config;
	config.groupTypes = {GT::Favourites, GT::MidiBanks, GT::LocalStorage, GT::DataSources};	// n2x (spec 3)
	config.tagGroups = {{TagType::CustomA, "Patch Type"}};

	auto ui = std::make_unique<pulpPatchManagerUi::PatchManagerUiRml>(pm, host, root, model, config);
	ui->attach();

	const auto frames = [&](const int _n)
	{
		for (int i = 0; i < _n; ++i)
		{
			pm.processPending();
			ui->tick(Rml::GetSystemInterface()->GetElapsedTime());
			view.render();
			std::this_thread::sleep_for(std::chrono::milliseconds(15));
		}
	};
	// after an action, waits until the searches it started have run on the loader thread and their results reached
	// the UI: _n frames in a row with the loader idle, within a deadline rather than a fixed number of frames
	const auto quiesce = [&](const int _n)
	{
		int idle = 0;
		for (int i = 0; i < 400 && idle < _n; ++i)
		{
			frames(1);
			idle = pm.isScanning() ? 0 : idle + 1;
		}
		CHECK(idle >= _n);
	};
	// waits until the database has loaded and every scan and search it caused, the trees' counts included, has run
	const auto settle = [&]
	{
		for (int i = 0; i < 400 && pm.isLoading(); ++i)
			frames(1);
		CHECK(!pm.isLoading());
		quiesce(6);
	};
	// types into an input as a user does: focus it with a click, then text input, Backspace to clear
	const auto typeInto = [&](Rml::Element* _input, const std::string& _text, const size_t _erase)
	{
		const auto off = _input->GetAbsoluteOffset(Rml::BoxArea::Border);
		const auto size = _input->GetBox().GetSize(Rml::BoxArea::Border);
		view.mouse_move(static_cast<int>(off.x + size.x * 0.5f), static_cast<int>(off.y + size.y * 0.5f));
		view.mouse_down(0);
		view.mouse_up(0);
		for (size_t i = 0; i < _erase; ++i)
		{
			view.key_down(Rml::Input::KI_BACK);
			view.key_up(Rml::Input::KI_BACK);
		}
		if (!_text.empty())
			view.text_input(_text);
		quiesce(3);
	};
	const auto click = [&](Rml::Element* _e, const int _modifiers = 0, const float _dx = -1.0f, const bool _settle = true)
	{
		const auto off = _e->GetAbsoluteOffset(Rml::BoxArea::Border);
		const auto size = _e->GetBox().GetSize(Rml::BoxArea::Border);
		const auto x = _dx >= 0 ? off.x + _dx : off.x + size.x * 0.75f;
		const auto y = off.y + size.y * 0.5f;
		view.mouse_move(static_cast<int>(x), static_cast<int>(y), _modifiers);
		if (std::getenv("PM_UI_DEBUG"))
		{
			auto* hit = context->GetElementAtPoint({x, y});
			std::cerr << "click " << _e->GetTagName() << "#" << _e->GetId() << " at " << x << "," << y << " box " << off.x << "," << off.y << " " << size.x << "x" << size.y << " hit " << (hit ? hit->GetAddress() : std::string("none")) << "\n";
		}
		view.mouse_down(0, _modifiers);
		view.mouse_up(0, _modifiers);
		if (_settle)
			quiesce(2);
	};

	settle();

	if (std::getenv("PM_UI_DEBUG"))
	{
		for (int i = 0; i < treeDs->GetNumChildren(); ++i)
		{
			auto* n = treeDs->GetChild(i);
			std::cerr << "node " << i << " tag=" << n->GetTagName() << " pm=" << n->GetAttribute<Rml::String>("data-pm", "") << " children=" << n->GetNumChildren() << " rml=" << n->GetInnerRML() << "\n";
		}
	}

	// Paste from Clipboard reads the clipboard as the original does: the product's copy format, or hex
	{
		using pulpPatchManagerUi::sysexFromClipboardText;
		using pulpPatchManagerUi::sysexFromHexText;
		const std::vector<uint8_t> one{0xf0, 0x33, 0x01, 0xf7};
		CHECK(sysexFromHexText("a patch: F0 33\n01 f7 (end)") == one);
		CHECK(sysexFromHexText("f0 3 f7").empty());	// odd number of digits
		CHECK(sysexFromHexText("no dump").empty());
		const std::string own = R"({"plugin":"NodalRed2x","pluginVersionNumber":"20226","formatVersion":1,"sysex":"F0 33 01 F7"})";
		CHECK(sysexFromClipboardText("NodalRed2x", own) == one);
		CHECK(sysexFromClipboardText("NodalRed2x", R"({"plugin":"NodalRed2x","pluginVersionNumber":20226,"formatVersion":1})").empty());	// parameters only
		CHECK(sysexFromClipboardText("Other", own) == one);	// another product's copy: the dump in its text
		// too old a copy: not its sysex field, the whole text as hex
		const std::string old = R"({"plugin":"NodalRed2x","pluginVersionNumber":10314,"formatVersion":1,"sysex":"F0 44 F7","x":"f0 55 f7"})";
		CHECK(sysexFromClipboardText("NodalRed2x", old) == sysexFromHexText(old));
		CHECK(sysexFromClipboardText("NodalRed2x", old) != (std::vector<uint8_t>{0xf0, 0x44, 0xf7}));
		// a copy is read back as the same dump, in the layout the framework's JSON type writes (CRLF line ends)
		const auto copy = pulpPatchManagerUi::clipboardTextForSysex("NodalRed2x", "2.2.26", 20226, {0xf0, 0x33, 0x0a, 0xf7});
		CHECK_EQ(copy, std::string("{\r\n  \"plugin\": \"NodalRed2x\",\r\n  \"pluginVersion\": \"2.2.26\",\r\n  \"pluginVersionNumber\": \"20226\",\r\n  \"formatVersion\": 1,\r\n  \"sysex\": \"f0 33 0a f7\"\r\n}"));
		CHECK(sysexFromClipboardText("NodalRed2x", copy) == (std::vector<uint8_t>{0xf0, 0x33, 0x0a, 0xf7}));
	}

	// spec 6: the empty database
	CHECK_EQ(join(visibleNodes(treeDs)), std::string("Favourites(0) | MIDI Banks | User(0) | Data Sources(0)"));
	CHECK_EQ(join(visibleNodes(treeTags)), std::string("Categories(0) | Uncategorized(0) | Tags(0) | Patch Type(0)"));
	CHECK_EQ(model.getPatchName(), std::string());
	CHECK_EQ(model.getStatus(), std::string());
	CHECK(rows(list).empty());

	// spec 2/3: a Folder source opens Data Sources; its folder child is nested and closed
	DataSource folder;
	folder.type = SourceType::Folder;
	folder.origin = DataSourceOrigin::Manual;
	folder.name = presets.string();
	pm.addDataSource(folder);
	settle();

	const auto folderTitle = "/.." + presets.string().substr(presets.string().find_last_of('/'));
	CHECK_EQ(join(visibleNodes(treeDs)), "Favourites(0) | MIDI Banks | User(0) | Data Sources(7) | " + folderTitle + "(7)");
	CHECK_EQ(join(visibleNodes(treeTags)), std::string("Categories(7) | Uncategorized(7) | Tags(7) | Legato(1) | Mono(2) | Poly(4) | Patch Type(7) | Program(7)"));

	// spec 3: the "+" on groups only
	{
		auto* ds = findNode(treeDs, "Data Sources");
		auto* midi = findNode(treeDs, "MIDI Banks");
		CHECK(ds && pulpPatchManagerUi::rml::helper::findChild(ds, "add") && pulpPatchManagerUi::rml::helper::findChild(ds, "add")->GetProperty<Rml::Style::Display>("display") != Rml::Style::Display::None);
		CHECK(ds && pulpPatchManagerUi::rml::helper::findChild(ds, "add")->GetAttribute<Rml::String>("src", "") == "pm-add-folder.png");
		CHECK(midi && pulpPatchManagerUi::rml::helper::findChild(midi, "add")->GetProperty<Rml::Style::Display>("display") == Rml::Style::Display::None);
		CHECK(pulpPatchManagerUi::rml::helper::findChild(findNode(treeDs, folderTitle), "add")->GetProperty<Rml::Style::Display>("display") == Rml::Style::Display::None);
	}

	// spec 3: a click left of the content toggles, the folder opens to show sub/ and its file
	{
		auto* node = findNode(treeDs, folderTitle);
		CHECK(node->IsPseudoClassSet("closed"));
		click(node, 0, 1.0f);	// left edge, inside the padding/indent
		const auto shown = join(visibleNodes(treeDs));
		CHECK(shown.find("sub(1)") != std::string::npos);
		CHECK(shown.find("bankA.syx(6)") != std::string::npos);
		click(findNode(treeDs, folderTitle), 0, 1.0f);
		CHECK(join(visibleNodes(treeDs)).find("sub(1)") == std::string::npos);
	}

	// spec 3/4: selecting the folder lists its patches and those below it, sorted by source then name
	click(findNode(treeDs, folderTitle));
	{
		const auto r = rows(list);
		std::vector<std::string> names;
		for (auto* e : r)
			names.push_back(rowName(e));
		CHECK_EQ(names.size(), size_t{7});
		CHECK_EQ(join(names), std::string("Alpha Bass | Beta Brass | Echo Pluck | Mono Lead  | Poly Keys  | Zeta Pad   | Sub One   "));
		CHECK(findNode(treeDs, folderTitle)->IsPseudoClassSet("selected"));
		CHECK_EQ(model.getStatus(), std::string("7 Patches"));
	}

	// spec 3: the data source selection is the parent search of the tag nodes
	click(findNode(treeDs, folderTitle), 0, 1.0f);
	click(findNode(treeDs, "bankA.syx"));
	CHECK_EQ(join(visibleNodes(treeTags)), std::string("Categories(6) | Uncategorized(6) | Tags(6) | Legato(1) | Mono(2) | Poly(3) | Patch Type(6) | Program(6)"));
	CHECK_EQ(rows(list).size(), size_t{6});

	// spec 4: a click selects and activates one patch for the current part, the info panel follows (spec 5)
	{
		const auto r = rows(list);
		click(r[2]);
		CHECK(r[2]->IsPseudoClassSet("selected"));
		CHECK_EQ(pm.activated.size(), size_t{1});
		CHECK_EQ(pm.activated.back().second, std::string("Mono Lead "));
		CHECK_EQ(model.getPatchName(), std::string("Mono Lead "));
		CHECK_EQ(model.getPatchDatasource(), std::string("bankA.syx"));
		CHECK_EQ(model.getStatus(), std::string("6 Patches, 1 selected"));
	}

	// spec 4: a pick more than 0.25 s after the last activation activates at once; further picks within 0.25 s
	// wait, then the last one activates. The rate limit runs on wall-clock time, so the picks are made back to back
	// with no frames between them: under load, settling after each could outlast the 0.25 s
	{
		const auto r = rows(list);
		const auto first = rowName(r[3]);
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		quiesce(2);
		const auto before = pm.activated.size();
		click(r[3], 0, -1.0f, false);
		click(r[1], 0, -1.0f, false);
		click(r[4], 0, -1.0f, false);
		CHECK_EQ(pm.activated.size(), before + 1);
		CHECK_EQ(pm.activated.back().second, first);
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		quiesce(2);
		CHECK_EQ(pm.activated.size(), before + 2);
		CHECK_EQ(pm.activated.back().second, std::string("Echo Pluck"));
	}

	// spec 4: Cmd adds to the selection and does not activate (two selected)
	{
		const auto before = pm.activated.size();
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		click(rows(list)[0], Rml::Input::KM_META);
		CHECK_EQ(model.getStatus(), std::string("6 Patches, 2 selected"));
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		quiesce(2);
		CHECK_EQ(pm.activated.size(), before);
	}

	// spec 4: prev/next use the search the patch was activated from, wrap, and highlight the row
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		click(rows(list)[5]);	// Beta Brass, the last
		const auto before = pm.activated.size();
		CHECK(pm.selectNextPreset(0));
		quiesce(2);
		CHECK_EQ(pm.activated.size(), before + 1);
		CHECK_EQ(pm.activated.back().second, std::string("Zeta Pad  "));
		CHECK(rows(list)[0]->IsPseudoClassSet("selected"));
		CHECK(!rows(list)[5]->IsPseudoClassSet("selected"));
		CHECK_EQ(model.getPatchName(), std::string("Zeta Pad  "));
		CHECK(pm.selectPrevPreset(0));
		quiesce(2);
		CHECK_EQ(pm.activated.back().second, std::string("Beta Brass"));
	}

	// spec 3: the tree search filters by lowercase substring and flattens nested items
	{
		auto* input = document->GetElementById("pm-search-tree-ds");
		CHECK(input != nullptr);
		typeInto(input, "ONE.SYX", 0);
		const auto shown = join(visibleNodes(treeDs));
		CHECK(shown.find("one.syx(1)") != std::string::npos);
		CHECK(shown.find("bankA.syx") == std::string::npos);
		typeInto(input, {}, 7);
	}

	// spec 4: the list search filters by name
	{
		auto* input = document->GetElementById("pm-search-list");
		typeInto(input, "pa", 0);
		std::vector<std::string> names;
		for (auto* e : rows(list))
			names.push_back(rowName(e));
		CHECK_EQ(join(names), std::string("Zeta Pad  "));
		typeInto(input, {}, 2);
		CHECK_EQ(rows(list).size(), size_t{6});
	}

	// spec 3: the tags tree selects several tags with Cmd (AND); a second click deselects
	{
		click(findNode(treeTags, "Poly"));
		CHECK_EQ(rows(list).size(), size_t{3});
		click(findNode(treeTags, "Program"), Rml::Input::KM_META);
		CHECK_EQ(rows(list).size(), size_t{3});
		click(findNode(treeTags, "Program"), Rml::Input::KM_META);
		click(findNode(treeTags, "Poly"));
		CHECK_EQ(rows(list).size(), size_t{6});	// back to the data source's list
	}

	// spec 3: the "+" of a group opens its menu; a source item's menu (right click)
	{
		const auto before = host.menus;
		auto* ds = findNode(treeDs, "Data Sources");
		click(pulpPatchManagerUi::rml::helper::findChild(ds, "add"));
		CHECK_EQ(host.menus, before + 1);
		CHECK(!host.lastMenu.empty() && host.lastMenu[0].label == "Add folders..." && host.lastMenu[1].label == "Add files...");
	}

	// drag and drop: a row dropped on a tag gets it and loses it again with Shift; on Favourites it gets the
	// Favourites tag; the Data Sources group takes no patches. Pointer moves with the button held, as the view
	// delivers a drag, through RmlUi's own drag events
	{
		const auto drag = [&](Rml::Element* _from, Rml::Element* _to, const int _mods)
		{
			const auto centre = [](Rml::Element* _e)
			{
				const auto off = _e->GetAbsoluteOffset(Rml::BoxArea::Border);
				const auto size = _e->GetBox().GetSize(Rml::BoxArea::Border);
				return Rml::Vector2f{off.x + size.x * 0.5f, off.y + size.y * 0.5f};
			};
			const auto a = centre(_from);
			const auto b = centre(_to);
			view.mouse_move(static_cast<int>(a.x), static_cast<int>(a.y), _mods);
			view.mouse_down(0, _mods);
			for (int i = 1; i <= 10; ++i)
				view.mouse_move(static_cast<int>(a.x + (b.x - a.x) * i / 10.0f), static_cast<int>(a.y + (b.y - a.y) * i / 10.0f), _mods);
			view.mouse_up(0, _mods);
			quiesce(3);
		};
		const auto tagsText = [&] { return join(visibleNodes(treeTags)); };
		CHECK(tagsText().find("Legato(1)") != std::string::npos);
		drag(rows(list)[0], findNode(treeTags, "Legato"), 0);
		CHECK(tagsText().find("Legato(2)") != std::string::npos);
		drag(rows(list)[0], findNode(treeTags, "Legato"), Rml::Input::KM_SHIFT);
		CHECK(tagsText().find("Legato(1)") != std::string::npos);

		drag(rows(list)[0], findNode(treeDs, "Favourites"), 0);
		CHECK(join(visibleNodes(treeDs)).find("Favourites(1)") != std::string::npos);

		const auto dsBefore = join(visibleNodes(treeDs));
		const auto tagsBefore = tagsText();
		drag(rows(list)[1], findNode(treeDs, "Data Sources"), 0);
		CHECK_EQ(join(visibleNodes(treeDs)), dsBefore);
		CHECK_EQ(tagsText(), tagsBefore);
	}

	// the skin's colour picker (Set Color...): laid out by its style sheet, a channel edit changes
	// the new colour, Confirm answers it
	{
		pluginLib::patchDB::Color picked = 0;
		bool answered = false;
		pulpPatchManagerUi::PatchManagerUiRml::openColorPicker(root, "tus_colorpicker.rml", 0xff123456u,
			[&](const pluginLib::patchDB::Color _c) { picked = _c; answered = true; });
		quiesce(3);
		auto* box = document->GetElementById("tus-colorpicker");
		CHECK(box != nullptr);
		if (box)
		{
			CHECK(box->GetComputedValues().display() == Rml::Style::Display::Flex);
			auto* textG = dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById("textG"));
			CHECK(textG && textG->GetValue() == "52");
			if (textG)
			{
				textG->SetValue("64");
				Rml::Dictionary params;
				textG->DispatchEvent(Rml::EventId::Change, params);
			}
			quiesce(2);
			auto* newText = document->GetElementById("textColorValueNew");
			CHECK(newText && newText->GetInnerRML() == "#124056");
			click(document->GetElementById("buttonConfirm"));
			quiesce(3);
			CHECK(answered && picked == 0xff124056u);
			CHECK(document->GetElementById("tus-colorpicker") == nullptr);
		}
	}

	// no product glue reacted to rows the patch manager owns
	CHECK_EQ(access.legacyRows, 0);

	ui.reset();
	view.close();

	std::cout << (g_failures ? "FAIL" : "PASS") << " (" << g_failures << " failure(s))\n";
	return g_failures ? 1 : 0;
}
