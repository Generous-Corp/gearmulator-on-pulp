// A product's editor behind the editor-host contract, as the AU v2 view factory opens it: the real product processor
// through the format adapter under Pulp's HeadlessHost, a ContractEditorSession over gmEditorFactory() (the path
// au_v2_contract_view.mm takes), and an offscreen window's content view as the host's view (the window is never
// shown). Data under a temporary TUS_DATA_FOLDER; dialogs through the test guard's TestDialogs.
//
//   create   the factory builds one editor, sized at the skin's size with its aspect ratio as the hint
//   attach   the editor opens its document and puts its surface view into the host's view
//   keys     Musical Typing: with nothing focused, and after a click that focuses no field, a letter key is declined
//            (the host gets it) and the surface holds no keyboard; a click into a text field holds it for text, and the
//            same key is then taken by the field
//   resize   a size at the aspect is taken and the surface follows it; one off the aspect is refused and the
//            nearest size is offered
//   close    detach takes the surface view out; closing the session destroys the editor; three open/close cycles
//            leave no editor alive and nothing in the host's view
//
// Every row has a control that has to read the other way. Exit 0 when every row passes; each check prints ok/FAIL.

#import <AppKit/AppKit.h>

#include "gmEditorFactory.h"
#include "gmFormatProcessor.h"

#include "configPulp.h"
#include "editorWindowPulp.h"
#include "pulpMessageBox.h"

#include "jucePluginEditorLib/patchmanager/patchmanager.h"
#ifdef GM_EDITOR_TEST_PRESET_STEP
#include "n2xLib/n2xstate.h"
#endif
#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"

#include "juceRmlUi/juceRmlComponent.h"

#include "RmlUi/Core/Context.h"
#include "RmlUi/Core/Element.h"
#include "RmlUi/Core/ElementDocument.h"

#include <pulp/format/contract_editor_session.hpp>
#include <pulp/native/input.hpp>
#include <pulp/format/editor_host.hpp>
#include <pulp/format/headless.hpp>
#include <pulp/platform/alert.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in the product's processor source

// The product under test (gm_pulp_editor_test sets them; Nodal's are the defaults): its plug-in identity and its skin's
// root file; GM_EDITOR_TEST_SKIN_SOURCE, the folder of that skin in the source tree, is copied as a user skin by the
// settings row
#ifndef GM_EDITOR_TEST_PLUGIN_NAME
#define GM_EDITOR_TEST_PLUGIN_NAME "Native Nodal Metal"
#define GM_EDITOR_TEST_BUNDLE_ID "com.pulp.importer.native-nodal-metal"
#define GM_EDITOR_TEST_SKIN_FILE "n2xTrancy.rml"
#endif

namespace
{
	// the ask-back's clock in the host-size rows: advanced by the test, never by the machine
	std::chrono::steady_clock::time_point g_manualNow{};
	std::chrono::steady_clock::time_point manualNow() { return g_manualNow; }

	namespace fs = std::filesystem;
	using namespace pulp::format;

	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		std::fflush(stdout);
		if (!_ok)
			++g_failures;
	}

	std::string sz(const uint32_t _w, const uint32_t _h)
	{
		return std::to_string(_w) + "x" + std::to_string(_h);
	}

	void spin(const double _seconds)
	{
		const auto end = [NSDate dateWithTimeIntervalSinceNow:_seconds];
		while ([end timeIntervalSinceNow] > 0)
		{
			NSEvent* e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.01] inMode:NSDefaultRunLoopMode dequeue:YES];
			if (e)
				[NSApp sendEvent:e];
		}
	}

	std::unique_ptr<pulp::format::Processor> createProduct()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{GM_EDITOR_TEST_PLUGIN_NAME, "Pulp Importer Proof", GM_EDITOR_TEST_BUNDLE_ID, "0.0.1", PluginCategory::Instrument},
			[] { return gmCreateProcessor(); });
	}

	int views(NSView* _v)
	{
		return static_cast<int>(_v.subviews.count);
	}
}

// The settings row, one process per step (pulp_gm_editor_settings runs them):
//   --settings write <root>               opens the editor, takes a host size at 1.5x (the layout stores scale 150)
//                                         and chooses a user skin (a copy of the product's skin under the root's skins/)
//   --settings read <root> persisted      a fresh process with the same root: the editor opens at scale 150 with that skin
//   --settings read <root> default        a root with no settings file: the default scale (100) and the built-in skin
//   --settings read <root> fitted         the same root on a screen smaller than the saved size: it opens smaller, and
//                                         the scale saved on disk stays 150
// The persisted scale is what these rows test, so every step but the last runs on an injected screen that holds any size.
#ifndef GM_PULP_SHARE_ORIGINAL_SETTINGS
#define GM_PULP_SHARE_ORIGINAL_SETTINGS 0
#endif

namespace
{
	// where the product keeps its files under the data root: its own folder (<name>.pulp), or the original's when the
	// build shares the original's settings
	std::string productFolderName()
	{
#if GM_PULP_SHARE_ORIGINAL_SETTINGS
		return JucePlugin_Name;
#else
		return std::string(JucePlugin_Name) + ".pulp";
#endif
	}

	int settingsMode(const std::string& _mode, const fs::path& _root, const std::string& _expect)
	{
		fs::create_directories(_root);
		setenv("TUS_DATA_FOLDER", _root.string().c_str(), 1);
		using jucePluginEditorLib::EditorWindowPulp;
		uint32_t defaultWidth = 0, defaultHeight = 0;
		std::ifstream(_root / "default-width.txt") >> defaultWidth >> defaultHeight;
		const bool fittedRow = _expect == "fitted";
		// the saved size at 150 is 1.5x the default; the small screen's fit area holds 3/4 of it
		const jucePluginEditorLib::WindowSize small{static_cast<int>(std::ceil(defaultWidth * 9.0 / 8 * 100 / EditorWindowPulp::ScreenFitPercent)),
			static_cast<int>(std::ceil(defaultHeight * 9.0 / 8 * 100 / EditorWindowPulp::ScreenFitPercent))};
		EditorWindowPulp::setVisibleScreenSizeForTest(fittedRow ? small : jucePluginEditorLib::WindowSize{1000000, 1000000});
		const auto product = _root / "The Usual Suspects" / productFolderName();
		const auto configFile = product / "config" / (std::string(JucePlugin_Name) + ".xml");
		// the scale saved before the open (a host's 1.5x is stored as 149.96, not 150)
		const double savedBefore = fittedRow ? jucePluginEditorLib::createConfigPulp(configFile.string())->getDoubleValue("scale", -1.0) : 0.0;
		if (_mode == "write")
		{
			auto seed = jucePluginEditorLib::createConfigPulp(configFile.string());
			seed->setValue("disclaimerSeen", true);
			seed->saveIfNeeded();
		}
		auto dialogs = std::make_unique<genericUI::pulpMessageBox::TestDialogs>([](const pulp::platform::AlertRequest& _r, const pulp::platform::AlertButtonPlan&, std::function<void(long)> _respond)
		{
			if (_r.title != "Device Initialization failed")
				_respond(0);
		});
		HeadlessHost host(&createProduct);
		host.prepare(48000.0, 256, 0, 2);
		auto* adapter = host.processor_as<pulpPluginLib::GmFormatProcessor>();
		auto* proc = adapter ? dynamic_cast<jucePluginEditorLib::Processor*>(&adapter->getGmProcessor()) : nullptr;
		if (!proc)
		{
			check(false, "settings: the product processor runs through the adapter");
			return 1;
		}
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 400, 300) styleMask:NSWindowStyleMaskBorderless
			backing:NSBackingStoreBuffered defer:YES];
		window.releasedWhenClosed = NO;
		auto session = ContractEditorSession::create(*host.processor(), host.state(), *pulpPluginLib::gmEditorFactory(), ContractEditorSession::HostHooks{});
		NativeParent parent;
		parent.kind = NativeParentKind::cocoa_view;
		parent.handle = (__bridge void*)window.contentView;
		const bool attached = session && session->attach(parent);
		spin(0.3);
		auto* state = proc->getEditorState();
		check(attached && state && state->getEditor(), "settings " + _mode + ": the editor opens and attaches");
		if (!attached || !state)
			return 1;
		const auto opened = session->size();
		const auto skin = state->getCurrentSkin();
		std::printf("     opened at %ux%u, skin %s / %s in %s, config scale %.1f\n", opened.width, opened.height, skin.displayName.c_str(),
			skin.filename.c_str(), skin.folder.c_str(), proc->getConfig().getDoubleValue("scale", -1));

		if (_mode == "write")
		{
			// the default opening width, for the read step to compare with (beside the settings, not in them)
			std::ofstream(_root / "default-width.txt") << opened.width << " " << opened.height;
			uint32_t w = opened.width * 3 / 2, h = opened.height * 3 / 2;
			session->constrain(w, h);
			check(session->set_size(w, h), "settings write: the host size " + sz(w, h) + " (1.5x) is taken");
			spin(0.2);
			check(std::lround(proc->getConfig().getDoubleValue("scale", 0)) == 150, "settings write: the layout stores scale 150 (" +
				std::to_string(proc->getConfig().getDoubleValue("scale", 0)) + ")");
			const auto userFolder = product / "skins" / "persist-skin";
			fs::create_directories(userFolder);
			std::error_code ec;
			fs::copy(GM_EDITOR_TEST_SKIN_SOURCE, userFolder, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
			jucePluginEditorLib::Skin user;
			user.displayName = "persist-skin";
			user.filename = GM_EDITOR_TEST_SKIN_FILE;
			user.folder = userFolder.string() + "/";
			const bool loaded = !ec && state->loadSkin(user);
			spin(0.3);
			check(loaded && state->getCurrentSkin().displayName == "persist-skin", "settings write: the user skin is chosen (" +
				state->getCurrentSkin().displayName + ")");
		}
		else
		{
			const bool persisted = _expect == "persisted";
			const auto scale = std::lround(proc->getConfig().getDoubleValue("scale", 100));
			// the opening size at 150: the default width (written beside the settings by a write step) x 1.5, to the
			// layout's rounding; at 100, the default width itself
			const bool bigOpen = std::abs(double(opened.width) - defaultWidth * 1.5) <= 3.0;
			if (fittedRow)
			{
				const auto area = EditorWindowPulp::fitArea(small);
				const int maxW = area.width, maxH = area.height;
				const bool fits = int(opened.width) <= maxW && int(opened.height) <= maxH && !bigOpen;
				// what is saved on disk, read afresh: the fitted open must not have written its own scale
				auto onDisk = jucePluginEditorLib::createConfigPulp(configFile.string());
				const double diskScale = onDisk->getDoubleValue("scale", -1.0);
				check(fits, "settings read (fitted): on a " + sz(uint32_t(small.width), uint32_t(small.height)) + " screen the saved 150% opens at " +
					sz(opened.width, opened.height) + ", smaller than " + sz(uint32_t(defaultWidth * 1.5), 0) + " and within " + sz(uint32_t(maxW), uint32_t(maxH)));
				check(scale == 150 && savedBefore > 0.0 && diskScale == savedBefore, "settings read (fitted): the saved scale is unchanged (" +
					std::to_string(savedBefore) + " before, in memory " + std::to_string(scale) + ", on disk " + std::to_string(diskScale) + ")");
				session->detach();
				session.reset();
				spin(0.2);
				[window close];
				EditorWindowPulp::setVisibleScreenSizeForTest({0, 0});
				std::printf("%s\n", g_failures ? "FAILED" : "all ok");
				return g_failures ? 1 : 0;
			}
			check(persisted ? (scale == 150 && bigOpen) : (scale == 100 && std::abs(double(opened.width) - defaultWidth) <= 1.0),
				"settings read (" + _expect + "): scale " + std::to_string(scale) + ", opened at " + sz(opened.width, opened.height));
			check(persisted ? (skin.displayName == "persist-skin" && !skin.folder.empty()) : skin.folder.empty(),
				"settings read (" + _expect + "): skin " + skin.displayName + (skin.folder.empty() ? " (built in)" : " (user)"));
		}
		session->detach();
		session.reset();
		spin(0.2);
		[window close];
		std::printf("%s\n", g_failures ? "FAILED" : "all ok");
		return g_failures ? 1 : 0;
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc >= 4 && std::string(_argv[1]) == "--settings")
	{
		@autoreleasepool
		{
			[NSApplication sharedApplication];
			[NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
			return settingsMode(_argv[2], _argv[3], _argc >= 5 ? _argv[4] : "");
		}
	}
	@autoreleasepool
	{
		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];

		const auto root = fs::temp_directory_path() / ("pulpGmEditorTest-" + std::to_string(::getpid()));
		fs::create_directories(root);
		setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
		{
			auto seed = jucePluginEditorLib::createConfigPulp((root / "The Usual Suspects" / productFolderName() / "config" /
				(std::string(JucePlugin_Name) + ".xml")).string());
			seed->setValue("disclaimerSeen", true);
			seed->saveIfNeeded();
		}
#ifdef GM_EDITOR_TEST_PRESET_STEP
		// the product's own presets folder holds a bank of six single patches (programs 0 to 5, in bank order) for the
		// preset step rows, and the product's preset step keys are on, as its plug-in turns them on
		pulpPluginLib::gmEditorPresetStepKeys(true);
		{
			std::vector<uint8_t> bank;
			for (uint8_t program = 0; program < 6; ++program)
			{
				n2x::State::SingleDump d{};
				n2x::State::createDefaultSingle(d, program, n2x::SysexByte::SingleDumpBankA);
				bank.insert(bank.end(), d.begin(), d.begin() + n2x::g_singleDumpSize);
			}
			const auto presets = root / "The Usual Suspects" / JucePlugin_Name / "presets";
			fs::create_directories(presets);
			std::ofstream f(presets / "bankA.syx", std::ios::binary);
			f.write(reinterpret_cast<const char*>(bank.data()), static_cast<std::streamsize>(bank.size()));
		}
#endif
		auto dialogs = std::make_unique<genericUI::pulpMessageBox::TestDialogs>([](const pulp::platform::AlertRequest& _r, const pulp::platform::AlertButtonPlan&, std::function<void(long)> _respond)
		{
			std::printf("     alert: %s | %s\n", _r.title.c_str(), _r.message.substr(0, 160).c_str());
			// the device start error's OK reveals the ROM folder: left open
			if (_r.title == "Device Initialization failed")
				return;
			_respond(0);
		});

		{
			// the editor rows below run on a screen that holds any size, whatever this machine's: the screen fit and
			// its ask-back have their own rows at the end
			jucePluginEditorLib::EditorWindowPulp::setVisibleScreenSizeForTest({1000000, 1000000});
			HeadlessHost host(&createProduct);
			host.prepare(48000.0, 256, 0, 2);
			auto* adapter = host.processor_as<pulpPluginLib::GmFormatProcessor>();
			auto* product = adapter ? dynamic_cast<jucePluginEditorLib::Processor*>(&adapter->getGmProcessor()) : nullptr;
			check(adapter && product, "the product processor runs through the adapter under the headless host");
			if (!product)
				return 1;

			// the host's view: an offscreen window's content view; the window is never ordered on screen
			NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 400, 300) styleMask:NSWindowStyleMaskBorderless
				backing:NSBackingStoreBuffered defer:YES];
			window.releasedWhenClosed = NO;
			NSView* hostView = window.contentView;

			std::vector<EditorSize> resizeRequests;
			const auto openSession = [&]
			{
				ContractEditorSession::HostHooks hooks;
				hooks.request_resize = [&](const EditorSize& _s) { resizeRequests.push_back(_s); return true; };
				return ContractEditorSession::create(*host.processor(), host.state(), *pulpPluginLib::gmEditorFactory(), std::move(hooks));
			};

			// ---- create
			check(pulpPluginLib::gmLiveEditors() == 0, "create control: no editor before the factory is asked");
			auto session = openSession();
			check(session && session->editor() && pulpPluginLib::gmLiveEditors() == 1, "create: the factory builds one editor for the product processor");
			if (!session || !session->editor())
				return 1;
			const auto hints = session->size_hints();
			const auto first = session->size();
			auto* state = product->getEditorState();
			auto* editor = state ? state->getEditor() : nullptr;
			auto* rml = editor ? editor->getRmlComponent() : nullptr;
			// the skin's own aspect: its document size (fixed window mode); a free window mode skin (Vavra) has none, and
			// sizes between its limits instead
			const bool freeMode = rml && rml->isFreeWindowMode();
			const auto doc = rml ? rml->getDocumentSize() : Rml::Vector2i{0, 0};
			const double docAspect = doc.y > 0 ? double(doc.x) / doc.y : 0.0;
			if (freeMode)
				check(hints.aspect_ratio == 0.0 && first.width == hints.preferred_width && first.height == hints.preferred_height &&
					hints.min_width > 0 && hints.min_width <= first.width && first.width <= hints.max_width,
					"create: a free window mode editor at " + sz(first.width, first.height) + ", no aspect, limits " + sz(hints.min_width, hints.min_height) +
					" .. " + sz(hints.max_width, hints.max_height));
			else
				check(hints.aspect_ratio > 0.0 && std::abs(hints.aspect_ratio - docAspect) < 0.001 && first.width == hints.preferred_width &&
					first.height == hints.preferred_height &&
					// each side rounds to a whole pixel: half a pixel of width, and half of height times the aspect
					std::abs(double(first.width) - first.height * hints.aspect_ratio) <= 0.5 + 0.5 * hints.aspect_ratio,
					"create: the editor is at the skin's size " + sz(first.width, first.height) + " with the skin's aspect ratio as the hint (" +
					std::to_string(hints.aspect_ratio) + ", document " + std::to_string(doc.x) + "x" + std::to_string(doc.y) + ")");
			check(editor && editor->getDocument() && state->getCurrentSkin().filename == GM_EDITOR_TEST_SKIN_FILE, "create: the editor state holds the product's skin document (" +
				(state ? state->getCurrentSkin().filename : std::string()) + ")");

			// ---- attach
			check(views(hostView) == 0 && rml && rml->getNativeView() == nullptr, "attach control: before attach the host's view is empty and the surface has no view");
			NativeParent parent;
			parent.kind = NativeParentKind::cocoa_view;
			parent.handle = (__bridge void*)hostView;
			const bool attached = session->attach(parent);
			spin(0.2);
			check(attached && views(hostView) == 1 && rml->getNativeView() != nullptr && ((__bridge NSView*)rml->getNativeView()).superview == hostView,
				"attach: the editor puts its surface view into the host's view");
			NativeParent none;
			check(!session->editor()->supports_parent(NativeParentKind::win32_window) && !session->editor()->attach(none),
				"attach control: an empty parent and a Windows parent are refused");

			// ---- keys
			// A host plays Musical Typing from the computer keys; an editor over it must let those through unless a text field
			// the user clicked into has focus. Offered as the surface offers them: the editor's answer is whether it took the key.
			if (rml)
			{
				using pulp::native::Key;
				using pulp::native::KeyKind;
				using pulp::native::PointerButton;
				using pulp::native::PointerKind;
				const auto keyEvent = [](const KeyKind _kind, const Key _key, const char* _chars)
				{
					pulp::native::KeyEvent e;
					e.kind = _kind;
					e.key = _key;
					e.characters = _chars;
					return e;
				};
				const auto pointer = [](const PointerKind _kind, const double _x, const double _y)
				{
					pulp::native::PointerEvent e;
					e.kind = _kind;
					e.x = _x;
					e.y = _y;
					if (_kind == PointerKind::down || _kind == PointerKind::up)
					{
						e.button = PointerButton::left;
						e.button_number = 0;
					}
					return e;
				};
				struct Letter { Key key; const char* chars; };
				const Letter letters[] = {{Key::a, "a"}, {Key::s, "s"}, {Key::d, "d"}, {Key::f, "f"}, {Key::w, "w"}, {Key::e, "e"}};
				// the letters offered down and up: the names of the ones the editor took
				const auto taken = [&]
				{
					std::string names;
					for (const auto& l : letters)
					{
						const bool down = rml->onKey(keyEvent(KeyKind::down, l.key, l.chars));
						const bool up = rml->onKey(keyEvent(KeyKind::up, l.key, l.chars));
						if (down || up)
							names += (names.empty() ? "" : ",") + std::string(l.chars) + (down ? "+" : "-") + (up ? "+" : "-");
					}
					return names;
				};
				bool rendered = false;
				rml->takeScreenshot([&](const juceRmlUi::RmlImage&) { rendered = true; });
				spin(0.3);
				const bool drew = rendered;
				for (int i = 0; i < 100 && !rendered; ++i)
					spin(0.02);
				check(rendered || drew, "keys: the document rendered before the input rows");

				const auto none = taken();
				std::printf("keys %s: no click: held %d, taken [%s]\n", GM_EDITOR_TEST_PLUGIN_NAME, rml->keyboardHold(), none.c_str());
				check(rml->keyboardHold() == 0 && none.empty(), "keys: with nothing focused the editor holds no keyboard and declines every letter (hold " +
					std::to_string(rml->keyboardHold()) + ", took [" + none + "])");

				// a click on the skin's own corner (no control, no field)
				rml->onPointer(pointer(PointerKind::move, 2, 2));
				rml->onPointer(pointer(PointerKind::down, 2, 2));
				rml->onPointer(pointer(PointerKind::up, 2, 2));
				spin(0.1);
				const auto afterClick = taken();
				{
					const auto* f = rml->getContext() ? rml->getContext()->GetFocusElement() : nullptr;
					std::printf("keys %s: focus after the click: <%s id=%s class=%s>\n", GM_EDITOR_TEST_PLUGIN_NAME, f ? f->GetTagName().c_str() : "-", f ? f->GetId().c_str() : "-",
						f ? f->GetClassNames().c_str() : "-");
				}
				std::printf("keys %s: click on the background: held %d, taken [%s]\n", GM_EDITOR_TEST_PLUGIN_NAME, rml->keyboardHold(), afterClick.c_str());
				check(rml->keyboardHold() != 2 && afterClick.empty(), "keys: after a click that focuses no field the keyboard is not held for text and every letter is declined (hold " +
					std::to_string(rml->keyboardHold()) + ", took [" + afterClick + "])");

				// control: a click into a text field holds the keyboard for text and the field takes the letters
				auto* document = rml->getDocument();
				auto* context = rml->getContext();
				if (document && context)
				{
					auto input = document->CreateElement("input");
					input->SetAttribute("type", "text");
					input->SetProperty("position", "absolute");
					input->SetProperty("left", "0px");
					input->SetProperty("top", "0px");
					input->SetProperty("width", "60px");
					input->SetProperty("height", "20px");
					input->SetProperty("z-index", "1000");
					auto* field = document->AppendChild(std::move(input));
					context->Update();
					rml->onPointer(pointer(PointerKind::move, 10, 10));
					rml->onPointer(pointer(PointerKind::down, 10, 10));
					rml->onPointer(pointer(PointerKind::up, 10, 10));
					spin(0.1);
					const bool focused = context->GetFocusElement() == field;
					const auto inField = taken();
					std::printf("keys %s: click into a text field: held %d, taken [%s]\n", GM_EDITOR_TEST_PLUGIN_NAME, rml->keyboardHold(), inField.c_str());
					check(focused && rml->keyboardHold() == 2 && !inField.empty(), "keys control: a click into a text field holds the keyboard for text and the field takes the letters (hold " +
						std::to_string(rml->keyboardHold()) + ", took [" + inField + "])");
					// leaving the field gives the keyboard back
					const double awayX = rml->getWidth() / 2.0;
					rml->onPointer(pointer(PointerKind::move, awayX, 2));
					rml->onPointer(pointer(PointerKind::down, awayX, 2));
					rml->onPointer(pointer(PointerKind::up, awayX, 2));
					spin(0.1);
					const auto afterLeave = taken();
#ifdef GM_EDITOR_TEST_PRESET_STEP
					const int idleHold = 1;	// the preset step keys keep the keyboard for keys after a click into the editor
#else
					const int idleHold = 0;
#endif
					check(rml->keyboardHold() == idleHold && afterLeave.empty(), "keys: a click away from the field gives the keyboard back and the letters are declined again (hold " +
						std::to_string(rml->keyboardHold()) + ", took [" + afterLeave + "])");
					document->RemoveChild(field);
				}
				else
					check(false, "keys control: the editor has a document and a context");
			}

#ifdef GM_EDITOR_TEST_PRESET_STEP
			// ---- preset step: the two buttons beside the LCD and the plain keys step the same way as the list's Up and Down
			if (rml && editor && editor->getPatchManager())
			{
				using pulp::native::Key;
				using pulp::native::KeyKind;
				using pulp::native::PointerButton;
				using pulp::native::PointerKind;
				auto* pm = editor->getPatchManager();
				auto* document = rml->getDocument();
				auto* context = rml->getContext();
				for (int i = 0; i < 400 && (pm->isLoading() || pm->isScanning()); ++i)
					spin(0.05);
				spin(0.5);
				pluginLib::patchDB::DataSourceNodePtr bank;
				{
					std::vector<pluginLib::patchDB::DataSourceNodePtr> sources;
					pm->getDataSources(sources);
					for (const auto& ds : sources)
						if (ds && ds->type == pluginLib::patchDB::SourceType::File && ds->name.find("bankA.syx") != std::string::npos)
							bank = ds;
				}
				check(bank != nullptr, "preset step: the product's presets folder shows its bank as a data source");
				const uint32_t part = pm->getCurrentPart();
				const auto selected = [&]() -> int
				{
					const auto key = pm->getState().getPatch(part);
					return key.program == pluginLib::patchDB::g_invalidProgram ? -1 : static_cast<int>(key.program);
				};
				const auto settle = [&] { for (int i = 0; i < 12; ++i) spin(0.05); };
				const auto start = [&](const uint32_t _program)
				{
					// past the rate limit of the previous activation
					spin(0.35);
					return pm->selectPatch(part, *bank, _program);
				};
				const auto pointer = [](const PointerKind _kind, const double _x, const double _y)
				{
					pulp::native::PointerEvent e;
					e.kind = _kind;
					e.x = _x;
					e.y = _y;
					if (_kind == PointerKind::down || _kind == PointerKind::up)
					{
						e.button = PointerButton::left;
						e.button_number = 0;
					}
					return e;
				};
				const auto clickCentre = [&](const char* _id)
				{
					auto* e = document ? document->GetElementById(_id) : nullptr;
					if (!e)
						return false;
					const auto off = e->GetAbsoluteOffset(Rml::BoxArea::Border);
					const auto size = e->GetBox().GetSize(Rml::BoxArea::Border);
					const double x = off.x + size.x * 0.5, y = off.y + size.y * 0.5;
					spin(0.35);
					rml->onPointer(pointer(PointerKind::move, x, y));
					rml->onPointer(pointer(PointerKind::down, x, y));
					rml->onPointer(pointer(PointerKind::up, x, y));
					settle();
					return true;
				};
				// the buttons by where they are: the upper one is the one the up arrow is drawn on
				std::string upperId, lowerId;
				if (document)
				{
					auto* prev = document->GetElementById("PresetPrev");
					auto* next = document->GetElementById("PresetNext");
					if (prev && next)
					{
						const bool prevUpper = prev->GetAbsoluteOffset(Rml::BoxArea::Border).y < next->GetAbsoluteOffset(Rml::BoxArea::Border).y;
						upperId = prevUpper ? "PresetPrev" : "PresetNext";
						lowerId = prevUpper ? "PresetNext" : "PresetPrev";
					}
				}
				check(!upperId.empty(), "preset step: the document has both preset buttons");
				if (bank && !upperId.empty())
				{
					check(start(3) && selected() == 3, "preset step: the bank's programs can be selected (3 selected: " + std::to_string(selected()) + ")");
					// the list's own direction, as its keys move: Up is the entry above (the lower program of the bank)
					check(clickCentre(upperId.c_str()) && selected() == 2, "preset step: the upper button (up arrow) selects the entry above, 3 to 2 (got " + std::to_string(selected()) + ")");
					check(clickCentre(lowerId.c_str()) && selected() == 3, "preset step: the lower button (down arrow) selects the entry below, 2 to 3 (got " + std::to_string(selected()) + ")");
					check(clickCentre(lowerId.c_str()) && selected() == 4, "preset step: the lower button again, 3 to 4 (got " + std::to_string(selected()) + ")");

					// the keys: after the clicks above the editor holds the keyboard for keys
					const auto keyEvent = [](const KeyKind _kind, const Key _key, const uint32_t _modifiers = 0, const bool _repeat = false)
					{
						pulp::native::KeyEvent e;
						e.kind = _kind;
						e.key = _key;
						e.modifiers = _modifiers;
						e.repeat = _repeat;
						return e;
					};
					const auto press = [&](const Key _key, const uint32_t _modifiers = 0)
					{
						spin(0.35);
						const bool down = rml->onKey(keyEvent(KeyKind::down, _key, _modifiers));
						const bool up = rml->onKey(keyEvent(KeyKind::up, _key, _modifiers));
						settle();
						return std::make_pair(down, up);
					};
					check(rml->keyboardHold() == 1, "preset step keys: after a click into the editor the surface holds the keyboard for keys, not text (hold " + std::to_string(rml->keyboardHold()) + ")");
					start(3);
					auto r = press(Key::up);
					check(r.first && r.second && selected() == 2, "preset step keys: Up selects the entry above and takes the key, 3 to 2 (got " + std::to_string(selected()) + ")");
					r = press(Key::down);
					check(r.first && r.second && selected() == 3, "preset step keys: Down selects the entry below, 2 to 3 (got " + std::to_string(selected()) + ")");
					r = press(Key::left_bracket);
					check(r.first && r.second && selected() == 2, "preset step keys: [ is Up, 3 to 2 (got " + std::to_string(selected()) + ")");
					r = press(Key::right_bracket);
					check(r.first && r.second && selected() == 3, "preset step keys: ] is Down, 2 to 3 (got " + std::to_string(selected()) + ")");
					// the key is the same step as the matching button
					{
						start(3);
						press(Key::up);
						const int byKey = selected();
						start(3);
						clickCentre(upperId.c_str());
						check(byKey == selected() && byKey == 2, "preset step keys: Up and the upper button land on the same entry (key " + std::to_string(byKey) + ", button " + std::to_string(selected()) + ")");
					}
					// controls: a modifier held, and the keys the host owns
					start(3);
					constexpr uint32_t cmd = pulp::native::modifier_command;
					r = press(Key::up, cmd);
					check(!r.first && selected() == 3, "preset step keys: Command+Up is declined and moves nothing (took " + std::to_string(r.first) + ", at " + std::to_string(selected()) + ")");
					r = press(Key::down, pulp::native::modifier_shift);
					check(!r.first && selected() == 3, "preset step keys: Shift+Down is declined and moves nothing (took " + std::to_string(r.first) + ", at " + std::to_string(selected()) + ")");
					r = press(Key::space);
					check(!r.first && selected() == 3, "preset step keys: Space is declined, the host keeps it");
					r = press(Key::escape);
					check(!r.first && selected() == 3, "preset step keys: Escape is declined, the host keeps it");
					r = press(Key::enter);
					check(!r.first && selected() == 3, "preset step keys: Return is declined, the host keeps it");
					r = press(Key::a);
					check(!r.first && selected() == 3, "preset step keys: a letter is declined (Musical Typing stays with the host)");
					{
						spin(0.35);
						rml->onPointer(pointer(PointerKind::move, 2, 2));
						rml->onPointer(pointer(PointerKind::down, 2, 2));
						const bool dragged = rml->onKey(keyEvent(KeyKind::down, Key::up));
						rml->onKey(keyEvent(KeyKind::up, Key::up));
						rml->onPointer(pointer(PointerKind::up, 2, 2));
						settle();
						check(!dragged && selected() == 3, "preset step keys: with the pointer button down (a knob being dragged) the key is declined");
					}
					// a text field with focus keeps its keys
					if (document && context)
					{
						auto input = document->CreateElement("input");
						input->SetAttribute("type", "text");
						input->SetProperty("position", "absolute");
						input->SetProperty("left", "0px");
						input->SetProperty("top", "0px");
						input->SetProperty("width", "60px");
						input->SetProperty("height", "20px");
						input->SetProperty("z-index", "1000");
						auto* field = document->AppendChild(std::move(input));
						context->Update();
						rml->onPointer(pointer(PointerKind::move, 10, 10));
						rml->onPointer(pointer(PointerKind::down, 10, 10));
						rml->onPointer(pointer(PointerKind::up, 10, 10));
						spin(0.1);
						const bool focused = context->GetFocusElement() == field;
						r = press(Key::up);
						check(focused && selected() == 3, "preset step keys: with a text field holding focus Up does not step the preset (got " + std::to_string(selected()) + ")");
						document->RemoveChild(field);
						rml->onPointer(pointer(PointerKind::move, 2, 2));
						rml->onPointer(pointer(PointerKind::down, 2, 2));
						rml->onPointer(pointer(PointerKind::up, 2, 2));
						spin(0.1);
					}
					// the host taking the keyboard back ends it: no key, until the user clicks into the editor again
					rml->onFocus(false);
					r = press(Key::up);
					check(!r.first && selected() == 3, "preset step keys: after the host took the keyboard (focus lost) Up is declined");
					rml->onFocus(true);
					rml->onPointer(pointer(PointerKind::move, 2, 2));
					rml->onPointer(pointer(PointerKind::down, 2, 2));
					rml->onPointer(pointer(PointerKind::up, 2, 2));
					settle();
					r = press(Key::up);
					check(r.first && selected() == 2, "preset step keys: a click into the editor arms it again (got " + std::to_string(selected()) + ")");
				}
			}
#endif
			else
				check(false, "keys: the editor has a surface");

			// ---- resize
			// fixed mode: 1.5x at the aspect; free mode: wider than tall, inside the limits
			uint32_t w = first.width * 3 / 2, h = freeMode ? first.height * 6 / 5 : first.height * 3 / 2;
			const NSSize hostBefore = hostView.frame.size;
			const bool constrained = session->constrain(w, h);
			const bool took = session->set_size(w, h);
			spin(0.1);
			check(constrained && took && session->size().width == w && rml->getWidth() == static_cast<int>(w) && rml->getHeight() == static_cast<int>(h),
				"resize: " + sz(w, h) + (freeMode ? " (free window mode)" : " at the aspect") + " is taken and the surface follows (" + sz(uint32_t(rml->getWidth()), uint32_t(rml->getHeight())) + ")");
			// the host's view kept its size (a CLAP host asks through set_size and leaves the plug-in's view to it)
			const NSSize viewSize = ((__bridge NSView*)rml->getNativeView()).frame.size;
			check(std::lround(viewSize.width) == long(w) && std::lround(viewSize.height) == long(h) && NSEqualSizes(hostView.frame.size, hostBefore),
				"resize: the editor's view takes " + sz(w, h) + " itself, the host's view unchanged (view " +
				sz(uint32_t(std::lround(viewSize.width)), uint32_t(std::lround(viewSize.height))) + ")");
			if (freeMode)
			{
				// below the minimum is refused, and the minimum offered instead
				const uint32_t small = hints.min_width > 20 ? hints.min_width - 20 : 1;
				const auto below = session->editor()->set_size({small, h, 1.0});
				const auto nearest = session->editor()->adjust_size({small, h, 1.0});
				check(!below && session->size().width == w && nearest.width >= hints.min_width,
					"resize control: " + sz(small, h) + " below the minimum width is refused and " + sz(nearest.width, nearest.height) + " offered instead");
			}
			else
			{
				const auto offAspect = session->editor()->set_size({w + 200, h, 1.0});
				const auto nearest = session->editor()->adjust_size({w + 200, h, 1.0});
				// at the aspect within rounding: the width within a pixel, or the height within half a pixel (a whole-pixel
				// height puts the width up to aspect / 2 off, more than a pixel for an aspect above 2)
				const bool atAspect = std::abs(double(nearest.width) - nearest.height * hints.aspect_ratio) <= 1.0 ||
					std::abs(double(nearest.height) - nearest.width / hints.aspect_ratio) <= 0.5 + 1e-6;
				check(!offAspect && session->size().width == w && atAspect,
					"resize control: " + sz(w + 200, h) + " off the aspect is refused and " + sz(nearest.width, nearest.height) + " offered instead");
				// a host size a pixel off the aspect (rounding) is taken as given
				const bool rounded = session->set_size(w + 1, h);
				check(rounded && rml->getWidth() == static_cast<int>(w + 1), "resize: a size one pixel off the aspect (" + sz(w + 1, h) + ") is taken as the host gave it");
			}
			session->set_size(first.width, first.height);

			// ---- a host that sets an off-aspect size without negotiating (a live frame drag that calls onSize and never
			// checkSizeConstraint): the editor keeps the skin's aspect; with the ask-back on (VST3, CLAP) it asks the
			// host for the nearest size it takes once the host's sizes settle, exactly once after a burst, never during
			// one; with it off (AU v2) it asks nothing and the host crops, as with the original
			if (!freeMode)
			{
				// the host's sizes 16 ms apart on a manual clock: the burst is exactly one, whatever the machine's load
				pulpPluginLib::gmEditorAskBackClockForTest(&manualNow);
				const auto burst = [&](const bool _askBack, int& _during, std::string& _sizes)
				{
					pulpPluginLib::gmEditorAskBackOffAspectHostSizes(_askBack);
					resizeRequests.clear();
					_during = 0;
					bool took = false;
					for (int i = 0; i < 10; ++i)
					{
						took = session->set_size(first.width + 100 + 10 * i, first.height) || took;
						spin(0.02);	// the editor's ticks run; the manual clock stands still between sizes
						g_manualNow += std::chrono::milliseconds(16);
						_during = static_cast<int>(resizeRequests.size());
					}
					spin(0.05);
					_during = static_cast<int>(resizeRequests.size());	// still none: only 16 ms have passed on the clock
					g_manualNow += std::chrono::milliseconds(200);	// the host's sizes have settled
					spin(0.1);
					for (const auto& r : resizeRequests)
						_sizes += (_sizes.empty() ? "" : ", ") + sz(r.width, r.height);
					session->set_size(first.width, first.height);
					spin(0.05);
					pulpPluginLib::gmEditorAskBackOffAspectHostSizes(false);
					return took;
				};
				int during = 0;
				std::string sizes;
				const bool took = burst(true, during, sizes);
				const auto n = resizeRequests.size();
				const auto back = n ? resizeRequests.back() : EditorSize{};
				check(!took && during == 0 && n == 1 && std::abs(double(back.width) - back.height * hints.aspect_ratio) <= 0.5 + 0.5 * hints.aspect_ratio,
					"host size: a burst of 10 off-aspect sizes 16 ms apart is refused, asks nothing during it and once after it (" +
					std::to_string(during) + " during, " + std::to_string(n) + " in all: " + sizes + ")");
				resizeRequests.clear();
				int duringOff = 0;
				std::string sizesOff;
				burst(false, duringOff, sizesOff);
				check(resizeRequests.empty(), "host size: with the ask-back off (AU v2) the same burst asks the host for nothing (" + sizesOff + ")");
				pulpPluginLib::gmEditorAskBackClockForTest(nullptr);
				resizeRequests.clear();
			}

			// ---- the corner resizer: a drag on the editor's bottom-right corner asks the host for a larger size, at the
			// skin's aspect in the fixed window mode, and the editor takes the size the host follows with
			{
				resizeRequests.clear();
				pulp::native::PointerEvent e;
				e.button = pulp::native::PointerButton::left;
				e.button_number = 0;
				const double cx = first.width - 4.0, cy = first.height - 4.0;
				e.kind = pulp::native::PointerKind::move; e.x = cx; e.y = cy; rml->onPointer(e);
				e.kind = pulp::native::PointerKind::down; rml->onPointer(e);
				for (int i = 1; i <= 10; ++i)
				{
					e.kind = pulp::native::PointerKind::drag;
					e.x = cx + 20.0 * i;
					e.y = cy + 10.0 * i;
					rml->onPointer(e);
				}
				e.kind = pulp::native::PointerKind::up; rml->onPointer(e);
				spin(0.1);
				const bool asked = !resizeRequests.empty();
				const EditorSize last = asked ? resizeRequests.back() : EditorSize{};
				const bool grew = asked && last.width > first.width && last.height > first.height;
				const bool atAspect = freeMode || (asked && std::abs(double(last.width) - last.height * hints.aspect_ratio) <= 0.5 + 0.5 * hints.aspect_ratio);
				check(grew && atAspect, "corner: a drag of +200,+100 on the bottom-right corner asks the host for " + sz(last.width, last.height) +
					(freeMode ? "" : " at the aspect") + " (" + std::to_string(resizeRequests.size()) + " requests, from " + sz(first.width, first.height) + ")");
				if (asked)
				{
					session->set_size(last.width, last.height);
					spin(0.1);
					check(rml->getWidth() == static_cast<int>(last.width) && rml->getHeight() == static_cast<int>(last.height),
						"corner: the editor takes the size the host follows with (" + sz(uint32_t(rml->getWidth()), uint32_t(rml->getHeight())) + ")");
				}
				session->set_size(first.width, first.height);
			}

			// ---- smoothness: a 30-step corner drag, the host following each request at once as the contract view does;
			// each step's time runs from the editor's request to the next presented frame at the requested size. The
			// gate is p95 under 16.7 ms with no step left showing a stale size. The test window is offscreen, where a
			// drawable is handed out at once, so this bounds the editor's own cost; on-screen pacing is the host check
			{
				using clock = std::chrono::steady_clock;
				const auto at = [](const std::pair<int, int> _ps, const uint32_t _w, const uint32_t _h, const double _k)
				{
					return std::abs(_ps.first - _w * _k) <= 1.0 && std::abs(_ps.second - _h * _k) <= 1.0;
				};
				const auto presentedAt = [&](const uint32_t _w, const uint32_t _h, const double _k) { return at(rml->getPresentedFrameSize(), _w, _h, _k); };
				const auto submittedAt = [&](const uint32_t _w, const uint32_t _h, const double _k) { return at(rml->getSubmittedFrameSize(), _w, _h, _k); };
				std::vector<double> submitMs;
				// the pixel scale of the test window
				const double k = window.backingScaleFactor > 0 ? window.backingScaleFactor : 1.0;
				std::string firstStale;
				resizeRequests.clear();
				std::vector<double> stepMs;
				int stale = 0;
				pulp::native::PointerEvent e;
				e.button = pulp::native::PointerButton::left;
				e.button_number = 0;
				const double cx = first.width - 4.0, cy = first.height - 4.0;
				// the pointer moves on the screen, as in the steady rows below: the view moves under it as it grows
				NSView* surface = (__bridge NSView*)rml->getNativeView();
				const NSPoint start = [window convertPointToScreen:[surface convertPoint:NSMakePoint(cx, surface.isFlipped ? cy : surface.bounds.size.height - cy) toView:nil]];
				const auto toView = [&](const NSPoint _screen)
				{
					const NSPoint p = [surface convertPoint:[window convertPointFromScreen:_screen] fromView:nil];
					return NSMakePoint(p.x, surface.isFlipped ? p.y : surface.bounds.size.height - p.y);
				};
				e.kind = pulp::native::PointerKind::move; e.x = cx; e.y = cy; rml->onPointer(e);
				e.kind = pulp::native::PointerKind::down; rml->onPointer(e);
				constexpr int Steps = 30;
				for (int i = 1; i <= Steps; ++i)
				{
					const auto before = resizeRequests.size();
					e.kind = pulp::native::PointerKind::drag;
					const NSPoint at = toView(NSMakePoint(start.x + 8.0 * i, start.y - 4.0 * i));	// screen y grows upwards
					e.x = at.x;
					e.y = at.y;
					const auto t0 = clock::now();
					rml->onPointer(e);
					if (resizeRequests.size() == before)
					{
						++stale;	// no request for this step: the editor stays at a size the pointer has left
						continue;
					}
					const auto req = resizeRequests.back();
					const auto frames0 = rml->getRenderedFrameCount();
					session->set_size(req.width, req.height);
					bool submitted = submittedAt(req.width, req.height, k);
					if (submitted)	// set_size rendered at once
						submitMs.push_back(std::chrono::duration<double, std::milli>(clock::now() - t0).count());
					bool shown = presentedAt(req.width, req.height, k);
					while (!shown && clock::now() - t0 < std::chrono::milliseconds(250))
					{
						spin(0.0005);
						if (!submitted && submittedAt(req.width, req.height, k))
						{
							submitted = true;
							submitMs.push_back(std::chrono::duration<double, std::milli>(clock::now() - t0).count());
						}
						shown = presentedAt(req.width, req.height, k);
					}
					if (shown && !submitted)
						submitMs.push_back(std::chrono::duration<double, std::milli>(clock::now() - t0).count());
					if (!shown)
					{
						if (firstStale.empty())
						{
							const auto ps = rml->getPresentedFrameSize();
							firstStale = "; first stale step " + std::to_string(i) + ": asked " + sz(req.width, req.height) + ", editor " +
								sz(uint32_t(rml->getWidth()), uint32_t(rml->getHeight())) + ", " + std::to_string(rml->getRenderedFrameCount() - frames0) +
								" frames presented in 250 ms, last at " + std::to_string(ps.first) + "x" + std::to_string(ps.second) + " px";
						}
						++stale;
					}
					else
						stepMs.push_back(std::chrono::duration<double, std::milli>(clock::now() - t0).count());
				}
				const auto beforeUp = resizeRequests.size();
				const auto lastDrag = resizeRequests.empty() ? EditorSize{} : resizeRequests.back();
				e.kind = pulp::native::PointerKind::up; rml->onPointer(e);
				check(resizeRequests.size() == beforeUp, "release: letting go of the corner asks the host for nothing more (" +
					std::to_string(resizeRequests.size() - beforeUp) + " requests after the last drag step, which asked " + sz(lastDrag.width, lastDrag.height) + ")");
				if (resizeRequests.size() > beforeUp)
					session->set_size(resizeRequests.back().width, resizeRequests.back().height);	// the host follows the last one too
				for (int i = 0; i < 50 && !resizeRequests.empty() && !presentedAt(resizeRequests.back().width, resizeRequests.back().height, k); ++i)
					spin(0.005);
				const auto pct95 = [](std::vector<double> _v) { std::sort(_v.begin(), _v.end()); return _v.empty() ? 1e9 : _v[std::min(_v.size() - 1, size_t(std::ceil(0.95 * _v.size())) - 1)]; };
				const double p95 = pct95(submitMs);	// the editor's own cost: request to a frame at the size submitted
				const double presentP95 = pct95(stepMs);	// plus the layer's drawable pacing, which an offscreen window does not keep
				const double maxMs = submitMs.empty() ? 1e9 : *std::max_element(submitMs.begin(), submitMs.end());
				const auto last = resizeRequests.empty() ? EditorSize{} : resizeRequests.back();
				const bool finalShown = !resizeRequests.empty() && rml->getWidth() == int(last.width) && rml->getHeight() == int(last.height) &&
					presentedAt(last.width, last.height, k);
				char buf[512];
				std::snprintf(buf, sizeof buf, "smooth: a %d-step corner drag: request to a frame submitted at the size p95 %.2f ms max %.2f ms; to presented p95 %.2f ms "
					"(offscreen drawable pacing, not gated); %d stale steps, final %s presented %s (scale %.2f, %zu requests)%s",
					Steps, submitMs.empty() ? 0.0 : p95, maxMs > 1e8 ? 0.0 : maxMs, stepMs.empty() ? 0.0 : presentP95, stale, sz(last.width, last.height).c_str(),
					finalShown ? "yes" : "no", k, resizeRequests.size(), firstStale.c_str());
				std::printf("%s\n", buf);
				check(k > 0.0 && stepMs.size() == size_t(Steps) && submitMs.size() == size_t(Steps) && stale == 0 && p95 < 16.7 && finalShown, buf);
				session->set_size(first.width, first.height);
				spin(0.05);
			}

			// ---- steady: corner drags off the aspect's diagonal, the host following each request at once as the AU v2
			// contract view does (its frame change sets the editor's size before the next pointer event). A user's
			// drag is rarely along the diagonal; each step's size must keep going the drag's way and move no further
			// than the pointer did, scaled by the aspect. A drag measured in the view instead of on the screen feeds
			// the view's own movement back into the size: with the view's top edge moving up as it grows, the size
			// runs away from the pointer. A size chosen against the previous step's answer swaps the
			// side that drives every other step and jumps back and forth by the gap between the two. The drag along
			// the diagonal never swaps sides, so it fails only when the drag is measured in the view; the others
			// fail under either defect
			{
				struct Drag { double dx, dy; const char* what; };
				const double a = freeMode || hints.aspect_ratio <= 0.0 ? 1.0 : hints.aspect_ratio;
				const Drag drags[] = {
					{a * 4.0, 4.0, "along the diagonal"},
					{9.0, 1.0, "mostly right"},
					{1.0, 7.0, "mostly down"},
					{6.0, 6.0, "at 45 degrees"},
					{-6.0, -2.0, "inwards, mostly left"},
					{-9.0, 0.0, "left only"},
					{0.0, -7.0, "up only"},
					{9.0, -3.0, "right and up"},
				};
				for (const auto& d : drags)
				{
					session->set_size(first.width, first.height);
					spin(0.02);
					resizeRequests.clear();
					// the pointer moves on the screen, as a hand moves it; each event carries its position in the editor's
					// view as the view is at that moment, which moves as the host follows (here the view grows from its
					// bottom-left corner, so its top edge moves up under the pointer)
					NSView* surface = (__bridge NSView*)rml->getNativeView();
					const auto toView = [&](const NSPoint _screen)
					{
						const NSPoint p = [surface convertPoint:[window convertPointFromScreen:_screen] fromView:nil];
						return NSMakePoint(p.x, surface.isFlipped ? p.y : surface.bounds.size.height - p.y);
					};
					pulp::native::PointerEvent e;
					e.button = pulp::native::PointerButton::left;
					e.button_number = 0;
					const double cx = first.width - 4.0, cy = first.height - 4.0;
					const NSPoint start = [window convertPointToScreen:[surface convertPoint:NSMakePoint(cx, surface.isFlipped ? cy : surface.bounds.size.height - cy) toView:nil]];
					e.kind = pulp::native::PointerKind::move; e.x = cx; e.y = cy; rml->onPointer(e);
					e.kind = pulp::native::PointerKind::down; rml->onPointer(e);
					constexpr int Steps = 30;
					for (int i = 1; i <= Steps; ++i)
					{
						const auto before = resizeRequests.size();
						e.kind = pulp::native::PointerKind::drag;
						const NSPoint at = toView(NSMakePoint(start.x + d.dx * i, start.y - d.dy * i));	// screen y grows upwards
						e.x = at.x;
						e.y = at.y;
						rml->onPointer(e);
						if (resizeRequests.size() > before)
							session->set_size(resizeRequests.back().width, resizeRequests.back().height);
					}
					const NSPoint end = toView(NSMakePoint(start.x + d.dx * Steps, start.y - d.dy * Steps));
					e.x = end.x;
					e.y = end.y;
					e.kind = pulp::native::PointerKind::up; rml->onPointer(e);
					// the drag's direction: where it ended against where it began
					const int sign = !resizeRequests.empty() && resizeRequests.back().width < first.width ? -1 : 1;
					// the most one step can move a side: the pointer's step on that side, or the other side's through
					// the aspect, plus a pixel of rounding
					const double maxStepW = std::max(std::abs(d.dx), std::abs(d.dy) * a) + 1.0;
					const double maxStepH = std::max(std::abs(d.dy), std::abs(d.dx) / a) + 1.0;
					int reversals = 0;
					double worstStep = 0.0;
					std::string seq;
					EditorSize prev = first;
					for (size_t i = 0; i < resizeRequests.size(); ++i)
					{
						const auto& r = resizeRequests[i];
						const int dw = int(r.width) - int(prev.width), dh = int(r.height) - int(prev.height);
						if (dw * sign < 0 || dh * sign < 0)
							++reversals;
						worstStep = std::max({worstStep, std::abs(dw) / maxStepW, std::abs(dh) / maxStepH});
						if (i < 8)
							seq += (i ? " " : "") + std::to_string(r.width);
						prev = r;
					}
					const bool moved = !resizeRequests.empty() && (int(prev.width) - int(first.width)) * sign > 0;
					char buf[512];
					std::snprintf(buf, sizeof buf, "steady: a 30-step corner drag %s (%+.1f, %+.1f per step), the host following each request: "
						"%zu requests, %d steps back, largest step %.2fx the pointer's, ends at %s (widths %s%s)", d.what, d.dx, d.dy,
						resizeRequests.size(), reversals, worstStep, sz(prev.width, prev.height).c_str(), seq.c_str(), resizeRequests.size() > 8 ? " ..." : "");
					check(moved && reversals == 0 && worstStep <= 1.0, buf);
				}
				session->set_size(first.width, first.height);
				spin(0.05);
			}

			// ---- close
			session->detach();
			spin(0.1);
			check(views(hostView) == 0 && rml->getNativeView() == nullptr && pulpPluginLib::gmLiveEditors() == 1,
				"close: detach takes the surface view out of the host's view; the editor stays until closed");
			session.reset();
			check(pulpPluginLib::gmLiveEditors() == 0, "close: closing the session destroys the editor");

			for (int i = 0; i < 3; ++i)
			{
				auto s = openSession();
				const bool ok = s && s->attach(parent);
				spin(0.05);
				const bool shown = views(hostView) == 1;
				s.reset();
				spin(0.05);
				if (!ok || !shown)
					check(false, "close: cycle " + std::to_string(i + 1) + " opened and attached");
			}
			check(pulpPluginLib::gmLiveEditors() == 0 && views(hostView) == 0, "close: after three open/attach/close cycles no editor is alive and the host's view is empty");
			auto kept = openSession();
			check(pulpPluginLib::gmLiveEditors() == 1, "close control: a session kept open is counted (1 alive)");
			kept.reset();
			check(product->getEditorState() == state, "close: the processor keeps one editor state across every open (as the JUCE window does)");

			// ---- a screen smaller than the editor (a laptop): the editor opens within the fit area of the screen's
			// usable area (85% of each side, and at least the margins less) at the skin's aspect; the control is the same
			// open on a screen that holds it
			{
				using jucePluginEditorLib::EditorWindowPulp;
				// the reference: the size an open takes with nothing to fit (earlier rows have stored a scale, so it need
				// not be the default)
				EditorWindowPulp::setVisibleScreenSizeForTest({1000000, 1000000});
				auto unbounded = openSession();
				const auto us = unbounded ? unbounded->size() : EditorSize{};
				unbounded.reset();
				EditorWindowPulp::setVisibleScreenSizeForTest({4000, 3000});
				auto roomy = openSession();
				const auto rs = roomy ? roomy->size() : EditorSize{};
				check(us.width > 0 && rs.width == us.width && rs.height == us.height, "screen control: on a 4000x3000 screen the editor opens at its size " +
					sz(rs.width, rs.height) + " (unfitted " + sz(us.width, us.height) + ")");
				roomy.reset();
				// a laptop's usable area, as Daniel's 14-inch one reports it, and the size an unfitted editor exceeds it by
				jucePluginEditorLib::WindowSize small{1512, 949};
				// a skin that opens smaller than that laptop's fit area (Nodal's 1137x598) is tried on a screen a little
				// smaller than the skin, so the same rows hold for every product
				if (const auto roomyArea = EditorWindowPulp::fitArea(small); int(us.width) <= roomyArea.width && int(us.height) <= roomyArea.height)
					small = {int(us.width) * 94 / 100, int(us.height) * 94 / 100};
				const auto area = EditorWindowPulp::fitArea(small);
				const int maxW = area.width, maxH = area.height;
				const bool smallControl = int(us.width) > maxW || int(us.height) > maxH;
				EditorWindowPulp::setVisibleScreenSizeForTest(small);
				auto& config = product->getConfig();
				config.setValue("scale", 150.0);	// the user's choice: a fitted open must keep it saved
				auto fitted = openSession();
				const double scaleAfterFit = config.getDoubleValue("scale", -1.0);
				const auto fs = fitted ? fitted->size() : EditorSize{};
				const auto fitsIn = [&](const EditorSize& _s) { return _s.width > 0 && int(_s.width) <= maxW && int(_s.height) <= maxH; };
				const auto onAspect = [&](const EditorSize& _s) { return freeMode || std::abs(double(_s.width) - _s.height * hints.aspect_ratio) <= 0.5 + 0.5 * hints.aspect_ratio; };
				check(smallControl && fitsIn(fs) && onAspect(fs), "screen: on a " + sz(uint32_t(small.width), uint32_t(small.height)) + " screen the editor opens at " +
					sz(fs.width, fs.height) + ", within its fit area " + sz(uint32_t(maxW), uint32_t(maxH)) + (freeMode ? "" : " at the aspect") +
					(smallControl ? "" : " (CONTROL BROKEN: the unfitted size fits the screen)"));

				// a host that imposes its own size over the fitted opening (a size it saved, the skin's default), past the
				// screen: the editor takes it (an AU v2 container keeps it whatever the editor answers) and asks the host
				// back for the fitted size on a later tick. Attached, so the session's idle runs
				const auto pastScreen = [&](ContractEditorSession& _s, uint32_t& _w, uint32_t& _h) -> std::pair<bool, std::vector<EditorSize>>
				{
					NativeParent p;
					p.kind = NativeParentKind::cocoa_view;
					p.handle = (__bridge void*)hostView;
					_s.attach(p);
					spin(0.05);
					resizeRequests.clear();
					_w = us.width;
					_h = us.height;
					const bool took = _s.set_size(_w, _h);
					spin(0.5);
					auto asked = resizeRequests;
					if (!asked.empty())
						_s.set_size(asked.back().width, asked.back().height);	// the host follows
					spin(0.1);
					return {took, asked};
				};
				if (fitted)
				{
					uint32_t bw = 0, bh = 0;
					const auto [took, asked] = pastScreen(*fitted, bw, bh);
					const auto now = fitted->size();
					const bool askedFit = asked.size() == 1 && fitsIn(asked.back()) && onAspect(asked.back());
					check(took && askedFit && now.width == asked.back().width && now.height == asked.back().height && int(bw) > maxW,
						"screen: a host size past the screen at the opening (" + sz(bw, bh) + ") is taken, and the host is asked back for " +
						(asked.empty() ? std::string("nothing") : sz(asked.back().width, asked.back().height)) + " (" + std::to_string(asked.size()) +
						" requests), which the editor takes (" + sz(now.width, now.height) + ")");
					check(std::abs(config.getDoubleValue("scale", -1.0) - 150.0) < 0.01, "screen: the host's size and its ask-back store no scale (150, now " +
						std::to_string(config.getDoubleValue("scale", -1.0)) + ")");
					fitted->detach();
				}

				// whatever size the host left the editor at, past the screen here, the GUI scale menu (the context
				// menu's entries call setGuiScale) gets it back: the smallest scale asks the host for its size, and the
				// editor takes the size the host follows with
				if (fitted && state)
				{
					fitted->set_size(us.width, us.height);
					resizeRequests.clear();
					state->evSetGuiScale(jucePluginEditorLib::g_guiScales.front());	// what the menu entry's setGuiScale fires
					spin(0.05);
					const auto want = resizeRequests.empty() ? EditorSize{} : resizeRequests.back();
					const bool asked = !resizeRequests.empty() && int(want.width) <= maxW && int(want.height) <= maxH;
					if (asked)
						fitted->set_size(want.width, want.height);
					spin(0.1);
					const auto ms = fitted->size();
					check(asked && ms.width == want.width && ms.height == want.height,
						"screen: from a host size past the screen, the GUI scale menu's " + std::to_string(jucePluginEditorLib::g_guiScales.front()) +
						"% asks the host for " + sz(want.width, want.height) + " (within " + sz(uint32_t(maxW), uint32_t(maxH)) + ") and the editor takes it (" +
						sz(ms.width, ms.height) + ", " + std::to_string(resizeRequests.size()) + " requests)");
				}
				fitted.reset();
				check(std::abs(scaleAfterFit - 150.0) < 0.01, "screen: a fitted open keeps the user's saved scale (150, now " + std::to_string(scaleAfterFit) + ")");

				// once the user has sized the window (a GUI scale of 150, past this screen), a host size past the screen is
				// theirs: taken as given, and the host is asked for nothing
				{
					auto chosen = openSession();
					if (chosen && state)
					{
						NativeParent p;
						p.kind = NativeParentKind::cocoa_view;
						p.handle = (__bridge void*)hostView;
						chosen->attach(p);
						spin(0.05);
						resizeRequests.clear();
						state->evSetGuiScale(150);
						const auto want = resizeRequests.empty() ? EditorSize{} : resizeRequests.back();
						const auto userAsks = resizeRequests.size();
						if (!resizeRequests.empty())
							chosen->set_size(want.width, want.height);
						spin(0.5);
						const auto now = chosen->size();
						check(userAsks == 1 && resizeRequests.size() == 1 && int(want.width) > maxW && now.width == want.width && now.height == want.height,
							"screen control: after the user chose 150% (" + sz(want.width, want.height) + ", past the screen) the host's size stands, " +
							std::to_string(resizeRequests.size() - userAsks) + " ask-backs");
						chosen->detach();
					}
				}
				config.setValue("scale", 150.0);

				// a process that sees no screen (a host process without window server access): the fit assumes a 13-inch
				// laptop's usable area instead of opening unfitted
				EditorWindowPulp::setVisibleScreenSizeForTest(EditorWindowPulp::NoScreenForTest);
				const auto unknownArea = EditorWindowPulp::fitArea(EditorWindowPulp::UnknownScreenSize);
				auto blind = openSession();
				const auto bs = blind ? blind->size() : EditorSize{};
				check(bs.width > 0 && int(bs.width) <= unknownArea.width && int(bs.height) <= unknownArea.height && onAspect(bs),
					"screen: with no screen visible the editor opens at " + sz(bs.width, bs.height) + ", within the fit area of a " +
					sz(uint32_t(EditorWindowPulp::UnknownScreenSize.width), uint32_t(EditorWindowPulp::UnknownScreenSize.height)) + " screen (" +
					sz(uint32_t(unknownArea.width), uint32_t(unknownArea.height)) + ")");
				blind.reset();
				config.removeValue("scale");
				EditorWindowPulp::setVisibleScreenSizeForTest({0, 0});
			}

			[window close];
		}
		dialogs.reset();
		std::error_code ec;
		fs::remove_all(root, ec);
	}
	std::printf("%s\n", g_failures ? "FAILED" : "all ok");
	return g_failures ? 1 : 0;
}
