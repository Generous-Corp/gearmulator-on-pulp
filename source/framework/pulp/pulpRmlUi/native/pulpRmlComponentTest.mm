// Tests the RmlComponent counterpart on its own: a document loaded through the
// upstream interfaces, updated by the main-thread timer and drawn by gearmulator's
// Metal renderer on Pulp's native surface. The fixtures are authored for this test.
//
// Usage: pulpRmlComponentTest <fixture directory> [more data directories, e.g. a font]
// Checks that need the window on screen are skipped, and say so, on a host whose
// session is locked or headless.

#import <AppKit/AppKit.h>

#include <cstdlib>
#include "juceRmlUi/juceRmlComponent.h"
#include "juceRmlUi/rmlElemCanvas.h"
#include "juceRmlUi/rmlDataProvider.h"
#include "juceRmlUi/rmlInterfaces.h"
#include "pulpRmlInterfaces.h"
#include "pulpPresentRetry.h"
#include "pulpResizeHold.h"

#include "juceUiLib/messageBox.h"

#include "RmlUi/Core/Element.h"
#include "RmlUi/Core/ElementDocument.h"
#include "RmlUi/Core/EventListener.h"
#include "RmlUi/Core/Context.h"
#include "RmlUi/Core/ComputedValues.h"
#include "RmlUi/Core/Core.h"
#include "RmlUi/Core/FontEngineInterface.h"
#include "RmlUi/Core/Elements/ElementFormControl.h"
#include "RmlUi/Lua/IncludeLua.h"

#include <pulp/native/input.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace
{
	int g_failures = 0;
	int g_skipped = 0;

	void skip(const std::string& _what)
	{
		std::printf("SKIP %s\n", _what.c_str());
		std::fflush(stdout);
		++g_skipped;
	}

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what.c_str());
		std::fflush(stdout);
		if (!_ok)
			++g_failures;
	}

	bool spinUntil(const std::function<bool()>& _done, const double _seconds = 5.0)
	{
		const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(_seconds);
		while (!_done())
		{
			if (std::chrono::steady_clock::now() > end)
				return false;
			// AppKit delivers window state (occlusion among it) as events, which only an event loop
			// dispatches; a bare run loop never updates occlusionState
			NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]
			                                      inMode:NSDefaultRunLoopMode dequeue:YES];
			if (event)
				[NSApp sendEvent:event];
		}
		return true;
	}

	void spinFor(const double _seconds)
	{
		spinUntil([] { return false; }, _seconds);
	}

	class DirectoryProvider final : public juceRmlUi::DataProvider
	{
	public:
		explicit DirectoryProvider(const std::vector<std::string>& _dirs)
		{
			for (const auto& dir : _dirs)
			for (const auto& e : std::filesystem::directory_iterator(dir))
			{
				if (!e.is_regular_file())
					continue;
				std::ifstream f(e.path(), std::ios::binary);
				m_files[e.path().filename().string()] = std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			}
		}

		const char* getResourceByFilename(const std::string& _name, uint32_t& _dataSize) override
		{
			const auto it = m_files.find(_name);
			if (it == m_files.end())
				return nullptr;
			_dataSize = static_cast<uint32_t>(it->second.size());
			return it->second.data();
		}

		std::vector<std::string> getAllFilenames() override
		{
			std::vector<std::string> names;
			for (const auto& [name, data] : m_files)
				names.push_back(name);
			return names;
		}

	private:
		std::map<std::string, std::string> m_files;
	};

	struct FrameCounter final : Rml::EventListener
	{
		int count = 0;
		void ProcessEvent(Rml::Event&) override { ++count; }
	};

	NSWindow* makeWindow(const CGFloat _w, const CGFloat _h)
	{
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(NSScreen.mainScreen.visibleFrame.origin.x + 40, NSScreen.mainScreen.visibleFrame.origin.y + 40, _w, _h)
		                                                styleMask:NSWindowStyleMaskBorderless
		                                                  backing:NSBackingStoreBuffered
		                                                    defer:NO];
		window.releasedWhenClosed = NO;
		// above other apps' windows, so that the window is not occluded on a desktop in use
		window.level = NSFloatingWindowLevel;
		[window orderFrontRegardless];
		return window;
	}

	juceRmlUi::RmlComponentConfig testConfig()
	{
		juceRmlUi::RmlComponentConfig config;
		config.includeDefaultTemplates = false;
		return config;
	}

	std::unique_ptr<juceRmlUi::RmlComponent> makeComponent(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider, const std::string& _root)
	{
		return std::make_unique<juceRmlUi::RmlComponent>(_interfaces, _provider, _root, 1.0f,
			[](juceRmlUi::RmlComponent&, Rml::Context&) {},
			[](juceRmlUi::RmlComponent&, Rml::Context&) {},
			testConfig());
	}

	// why a window does not count as on screen, for the skip message
	std::string describeWindow(NSWindow* _window)
	{
		std::string r = "window visible=" + std::to_string(_window.isVisible ? 1 : 0);
		r += " occlusionVisible=" + std::to_string((_window.occlusionState & NSWindowOcclusionStateVisible) ? 1 : 0);
		r += " miniaturized=" + std::to_string(_window.isMiniaturized ? 1 : 0);
		r += " onAScreen=" + std::to_string(_window.screen != nil ? 1 : 0);
		r += " mainDisplayAsleep=" + std::to_string(CGDisplayIsAsleep(CGMainDisplayID()) ? 1 : 0);
		r += " level=" + std::to_string(static_cast<long>(_window.level));
		return r;
	}

	void testDrawsTheDocument(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		auto component = makeComponent(_interfaces, _provider, "component_box.rml");
		check(component->getDocument() != nullptr, "document: loaded through the upstream file interface");
		check(component->getDocumentSize() == Rml::Vector2i(200, 100), "document: size from the body, 200x100 at scale 1");

		NSWindow* window = makeWindow(200, 100);
		component->setSize(200, 100);
		check(component->attach((__bridge void*)window.contentView), "component: attaches to the window's view");
		check(spinUntil([&] { return component->getRenderer() == juceRmlUi::RmlComponent::Renderer::Metal; }), "component: renderer is Metal");

		juceRmlUi::RmlImage shot;
		bool got = false;
		if (!spinUntil([&] { return component->isOnScreen(); }, 2.0))
		{
			skip("screenshot and pixel checks: the window is not on screen on this host (locked or headless session, display asleep, or occluded): " + describeWindow(window));
			component->detach();
			component.reset();
			[window close];
			return;
		}
		// the renderer's first frame reads back black (its targets settle on the second), as in
		// the original; let a few frames pass before reading one back
		spinFor(0.3);
		check(component->takeScreenshot([&](const juceRmlUi::RmlImage& _image) { shot = _image; got = true; }), "screenshot: requested");
		check(spinUntil([&] { return got; }), "screenshot: delivered on the main thread by update()");

		const float scale = component->getOpenGLRenderingScale();
		check(shot.width == static_cast<uint32_t>(200 * scale) && shot.height == static_cast<uint32_t>(100 * scale),
		      "screenshot: render size = logical size x backing scale " + std::to_string(scale));
		if (got && !shot.pixels.empty())
		{
			auto px = [&](const uint32_t _x, const uint32_t _y)
			{
				const size_t i = (static_cast<size_t>(_y) * shot.width + _x) * 4;
				return std::array<uint8_t, 4>{shot.pixels[i], shot.pixels[i + 1], shot.pixels[i + 2], shot.pixels[i + 3]};
			};
			const auto box = px(shot.width / 4, shot.height / 2);
			const auto bg = px(shot.width * 3 / 4, shot.height / 2);
			char values[96];
			std::snprintf(values, sizeof(values), " (BGRA %d %d %d %d)", box[0], box[1], box[2], box[3]);
			check(box[2] >= 250 && box[1] <= 5 && box[0] <= 5, std::string("screenshot: the #box element reads red") + values);
			check(bg[2] <= 5 && bg[1] <= 5 && bg[0] <= 5, "screenshot control: the body beside it reads black");
		}

		component->detach();
		component.reset();
		[window close];
	}

	void testFrameEvent(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider, const std::string& _root, const bool _expectFrames)
	{
		auto component = makeComponent(_interfaces, _provider, _root);
		FrameCounter counter;
		component->getDocument()->AddEventListener("frame", &counter);

		NSWindow* window = makeWindow(200, 100);
		component->setSize(200, 100);
		component->attach((__bridge void*)window.contentView);
		if (!spinUntil([&] { return component->isOnScreen(); }, 2.0))
		{
			skip("LUA-frame on " + _root + ": the window is not on screen on this host (locked or headless session)");
			component->detach();
			component.reset();
			[window close];
			return;
		}

		spinFor(1.0);
		const int visibleFrames = counter.count;

		if (_expectFrames)
		{
			// 60 Hz default cap: about 60 in one second; the test only needs "many, not unbounded"
			check(visibleFrames >= 20 && visibleFrames <= 75, "LUA-frame: dispatched every frame with onframe, capped near 60 Hz (" + std::to_string(visibleFrames) + "/s)");

			[window orderOut:nil];
			spinFor(0.3);
			const int atHide = counter.count;
			spinFor(1.0);
			check(counter.count - atHide <= 1, "LUA-frame: stops while the editor is not on screen (" + std::to_string(counter.count - atHide) + " after hiding)");
		}
		else
		{
			check(visibleFrames == 0, "LUA-frame control: a body without onframe gets no frame events (" + std::to_string(visibleFrames) + ")");
		}

		component->getDocument()->RemoveEventListener("frame", &counter);
		component->detach();
		component.reset();
		[window close];
	}
}

namespace
{
	struct KeyUpCounter final : Rml::EventListener
	{
		std::vector<int> keys;
		void ProcessEvent(Rml::Event& _e) override { keys.push_back(_e.GetParameter<int>("key_identifier", 0)); }
	};

	pulp::native::PointerEvent pointer(const pulp::native::PointerKind _kind, const double _x, const double _y)
	{
		pulp::native::PointerEvent e;
		e.kind = _kind;
		e.x = _x;
		e.y = _y;
		if (_kind == pulp::native::PointerKind::down || _kind == pulp::native::PointerKind::up)
		{
			e.button = pulp::native::PointerButton::left;
			e.button_number = 0;
		}
		return e;
	}

	pulp::native::KeyEvent key(const pulp::native::KeyKind _kind, const pulp::native::Key _key, const std::string& _chars)
	{
		pulp::native::KeyEvent e;
		e.kind = _kind;
		e.key = _key;
		e.characters = _chars;
		return e;
	}

	void testInput(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		using namespace pulp::native;
		auto component = makeComponent(_interfaces, _provider, "component_input.rml");
		NSWindow* window = makeWindow(300, 200);
		component->setSize(300, 200);
		component->attach((__bridge void*)window.contentView);
		spinUntil([&] { return component->isOnScreen() && component->getOpenGLRenderingScale() > 0; }, 2.0);
		spinFor(0.2);

		auto* context = component->getContext();
		auto hoverId = [&] { auto* h = context->GetHoverElement(); return h ? h->GetId() : std::string(); };

		component->onPointer(pointer(PointerKind::move, 50, 50));
		check(hoverId() == "box", "pointer: a move over #box hovers it (logical points to render pixels)");
		component->onPointer(pointer(PointerKind::leave, 50, 50));
		check(hoverId().empty(), "pointer: leave clears the hover");

		// click into the text field, then type. RmlUi lays out a text input's lines when it is
		// rendered, and a click into one that never was dereferences an empty line list: in
		// the editor nothing is clickable before it is on screen, so this needs the window there.
		if (!component->isOnScreen())
		{
			skip("text field typing: the window is not on screen on this host (locked or headless session)");
		}
		else
		{
			// a frame has to be rendered first (the text input lays out its lines when rendered);
			// a delivered screenshot proves one was
			bool rendered = false;
			component->takeScreenshot([&](const juceRmlUi::RmlImage&) { rendered = true; });
			check(spinUntil([&] { return rendered; }, 2.0), "keys: the document rendered before the click");

			// click into the text field, then type
			component->onPointer(pointer(PointerKind::move, 200, 20));
			component->onPointer(pointer(PointerKind::down, 200, 20));
			component->onPointer(pointer(PointerKind::up, 200, 20));
			auto* field = dynamic_cast<Rml::ElementFormControl*>(component->getDocument()->GetElementById("field"));
			check(field && context->GetFocusElement() == field, "pointer: a click focuses the text field");
			component->onFocus(true);

			// as the surface does: a key the client declines becomes text input, a consumed one does not
			if (!component->onKey(key(KeyKind::down, Key::a, "a")))
				component->onText("a");
			component->onKey(key(KeyKind::up, Key::a, "a"));
			check(field && field->GetValue() == "a", "keys: typing a gives \"a\", the duplicate text input is dropped (" + (field ? field->GetValue() : std::string("-")) + ")");

			component->onText("\xc3\xa9");	// composed text with no key event, as an input method sends it
			check(field && field->GetValue() == "a\xc3\xa9", "keys: composed text without a key reaches the field");


		}
		// a key held across a focus change is released
		KeyUpCounter ups;
		component->getDocument()->AddEventListener(Rml::EventId::Keyup, &ups, true);
		component->onFocus(true);
		component->onKey(key(KeyKind::down, Key::b, "b"));
		check(ups.keys.empty(), "focus control: no key-up while the key is held");
		component->onFocus(false);
		check(ups.keys.size() == 1 && ups.keys[0] == Rml::Input::KI_B, "focus: losing focus releases the held key");
		component->getDocument()->RemoveEventListener(Rml::EventId::Keyup, &ups, true);

		// wheel over the scroll area; the scroll animates over rendered frames
		auto* scroller = component->getDocument()->GetElementById("scroller");
		if (!component->isOnScreen())
			skip("wheel scrolling: the window is not on screen on this host (locked or headless session)");
		else
		{
		component->onPointer(pointer(PointerKind::move, 200, 110));
		WheelEvent w;
		w.x = 200;
		w.y = 110;
		w.dy = -3;	// three detents towards the user: content moves up, scrolls down
		component->onWheel(w);
		const auto* hover = context->GetHoverElement();
		const std::string hoverId = hover ? hover->GetId() : std::string("-");
		check(spinUntil([&] { return scroller->GetScrollTop() > 0; }, 2.0), "wheel: scrolls the area under the pointer down (" + std::to_string(scroller->GetScrollTop())
			+ "; hover " + hoverId + ", scroll height " + std::to_string(scroller->GetScrollHeight()) + ", client height " + std::to_string(scroller->GetClientHeight()) + ")");
		}

		component->detach();
		component.reset();
		[window close];
	}
}

namespace
{
	// The original sets RmlUi's dp ratio to render width / document width, and RmlUi then
	// truncates a font size to whole pixels: on Nodal (2275 dp wide, shown 1137 points wide)
	// 28 dp text gets a 27 px face at 2x. A lane that kept the ratio at 1 drew 28 px.
	void checkDpRatio(juceRmlUi::RmlComponent& _component, const int _renderWidth, const std::string& _label)
	{
		const float expectedRatio = static_cast<float>(_renderWidth) / 2275.0f;
		const float ratio = _component.getContext()->GetDensityIndependentPixelRatio();
		check(std::abs(ratio - expectedRatio) < 1e-6f, _label + ": dp ratio = render width / document width = " + std::to_string(_renderWidth) + "/2275 (" + std::to_string(ratio) + ")");

		auto* label = _component.getDocument()->GetElementById("label");
		label->GetOwnerDocument()->UpdateDocument();
		const float size = label->GetComputedValues().font_size();
		check(std::abs(size - 28.0f * expectedRatio) < 1e-3f, _label + ": 28dp computes to " + std::to_string(size) + " px");
		// RmlUi asks the font engine for a face of (int)font_size pixels
		const auto handle = label->GetFontFaceHandle();
		const int face = handle ? Rml::GetFontEngineInterface(_component.getInterfaces().getCoreInstance())->GetFontMetrics(handle).size : -1;
		const int expectedFace = static_cast<int>(28.0f * expectedRatio);
		check(face == expectedFace, _label + ": a 28dp element gets a " + std::to_string(expectedFace) + " px face (" + std::to_string(face) + ")");
	}

	// B2: a click into a text field that was never rendered crashes RmlUi (an empty line list in
	// WidgetTextInput::CalculateCharacterIndex). A user or a host sending early mouse events can do
	// that before the editor's first frame, so the component drops clicks until the document has
	// rendered. Here the window is never ordered in, so nothing renders: without the guard the
	// click crashes this process.
	void testClickBeforeFirstRender(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		using namespace pulp::native;
		auto component = makeComponent(_interfaces, _provider, "component_input.rml");
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 300, 200)
		                                               styleMask:NSWindowStyleMaskBorderless
		                                                 backing:NSBackingStoreBuffered
		                                                   defer:NO];
		window.releasedWhenClosed = NO;	// never ordered in
		component->setSize(300, 200);
		check(component->attach((__bridge void*)window.contentView), "B2: attaches to a window that is never shown");
		// no run loop turn yet: the first frame (owed even to a hidden window) has not been drawn
		check(component->getRenderedFrameCount() == 0, "B2: nothing has rendered before the run loop turns");

		auto* field = dynamic_cast<Rml::ElementFormControl*>(component->getDocument()->GetElementById("field"));
		component->onPointer(pointer(PointerKind::move, 200, 20));
		component->onPointer(pointer(PointerKind::down, 200, 20));
		component->onPointer(pointer(PointerKind::up, 200, 20));
		check(true, "B2: a click into a never-rendered text field does not crash");
		check(field && component->getContext()->GetFocusElement() != field, "B2: the click before the first render is dropped (the field is not focused)");

		component->detach();
		component.reset();
		[window close];
	}

	// A window AppKit reports hidden (here one never ordered in; in use, a remote-desktop or screen-sharing session or a
	// display nobody watches) still gets the editor's first frame and the frames after a change, but none while idle
	// The renderer replaced (the editor's view detached and attached again, as a host does when it closes and reopens
	// the window): the images the document decoded are drawn by the new renderer as by the first. The first renderer
	// keeps the textures decoded at load; a replacement must release the old renderer's, or the image draws from
	// textures that renderer took with it. In a window never ordered in: each screenshot request renders a frame.
	void testRendererReplaced(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		auto component = makeComponent(_interfaces, _provider, "component_image.rml");
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
		                                               styleMask:NSWindowStyleMaskBorderless
		                                                 backing:NSBackingStoreBuffered
		                                                   defer:NO];
		window.releasedWhenClosed = NO;	// never ordered in
		component->setSize(200, 100);
		// the image's pixel and the body's beside it, from the most recent screenshot that reads red; a screenshot
		// request on a loaded machine can go unanswered for a while, so the retries run on a deadline, not a count
		const auto readImage = [&](std::string& _values)
		{
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			for (int i = 0; i < 10 || std::chrono::steady_clock::now() < deadline; ++i)
			{
				juceRmlUi::RmlImage shot;
				bool got = false;
				if (!component->takeScreenshot([&](const juceRmlUi::RmlImage& _image) { shot = _image; got = true; }) || !spinUntil([&] { return got; }, 2.0) ||
					shot.pixels.empty())
					continue;
				const auto at = [&](const uint32_t _x, const uint32_t _y) { return &shot.pixels[(static_cast<size_t>(_y) * shot.width + _x) * 4]; };
				const uint8_t* pic = at(shot.width / 4, shot.height / 2);
				const uint8_t* bg = at(shot.width * 3 / 4, shot.height / 2);
				char v[96];
				std::snprintf(v, sizeof v, "image BGRA %d %d %d, body %d %d %d", pic[0], pic[1], pic[2], bg[0], bg[1], bg[2]);
				_values = v;
				if (pic[2] >= 250 && pic[1] <= 5 && pic[0] <= 5 && bg[2] <= 5)
					return true;
				spinFor(0.05);
			}
			return false;
		};
		std::string values;
		check(component->attach((__bridge void*)window.contentView), "renderer replaced: attaches to a window that is never shown");
		check(spinUntil([&] { return component->getRenderer() == juceRmlUi::RmlComponent::Renderer::Metal; }), "renderer replaced: the first renderer is Metal");
		check(readImage(values), "renderer replaced: the first renderer draws the image red beside the black body (" + values + ")");
		component->detach();
		spinFor(0.2);
		check(component->attach((__bridge void*)window.contentView), "renderer replaced: attaches again");
		check(spinUntil([&] { return component->getRenderer() == juceRmlUi::RmlComponent::Renderer::Metal; }), "renderer replaced: a new Metal renderer");
		check(readImage(values), "renderer replaced: the new renderer draws the image red as well (" + values + ")");

		// A renderer outlives its editor for a grace period (here 300 ms): reopening inside it draws from the textures
		// that stayed, and after it from new ones
		setenv("GM_PULP_RENDERER_GRACE_MS", "300", 1);
		component->detach();
		spinFor(0.05);
		check(component->attach((__bridge void*)window.contentView), "grace: reattaches inside the grace period");
		check(readImage(values), "grace: the kept renderer draws the image red (" + values + ")");
		component->detach();
		spinFor(1.0);
		check(component->attach((__bridge void*)window.contentView), "grace: reattaches after the grace period ended");
		check(readImage(values), "grace: a new renderer after the release draws the image red (" + values + ")");
		component->detach();
		unsetenv("GM_PULP_RENDERER_GRACE_MS");
		component.reset();	// destroyed with the grace period of its default length still pending: the destructor ends it
		check(true, "grace: a component destroyed during the grace period ends it without a crash");
		[window close];
	}

	void testHiddenFrames(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		auto component = makeComponent(_interfaces, _provider, "component_box.rml");
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
		                                               styleMask:NSWindowStyleMaskBorderless
		                                                 backing:NSBackingStoreBuffered
		                                                   defer:NO];
		window.releasedWhenClosed = NO;	// never ordered in
		component->setSize(200, 100);
		check(component->attach((__bridge void*)window.contentView), "hidden frames: attaches to a window that is never shown");
		check(!component->isOnScreen(), "hidden frames: the window is not on screen");
		const bool first = spinUntil([&] { return component->getRenderedFrameCount() >= 1; }, 2.0);
		check(first, "hidden frames: the first frame is drawn although the window is hidden (" + std::to_string(component->getRenderedFrameCount()) + ")");
		spinFor(0.5);
		const auto settled = component->getRenderedFrameCount();
		spinFor(1.0);
		check(component->getRenderedFrameCount() == settled,
		      "hidden frames: idle, nothing more is drawn (" + std::to_string(component->getRenderedFrameCount() - settled) + " frames in 1 s)");

		if (auto* box = component->getDocument()->GetElementById("box"))
			box->SetProperty("width", "50px");
		component->enqueueUpdate();
		check(spinUntil([&] { return component->getRenderedFrameCount() > settled; }, 2.0), "hidden frames: a change is drawn while hidden");
		spinFor(0.5);
		const auto changed = component->getRenderedFrameCount() - settled;
		check(changed >= 1 && changed <= 3, "hidden frames: a change costs at most the 3 updates RmlUi settles in (" + std::to_string(changed) + ")");
		const auto after = component->getRenderedFrameCount();
		spinFor(1.0);
		check(component->getRenderedFrameCount() == after, "hidden frames: idle again after the change");

		component->detach();
		component.reset();
		[window close];
	}

	// A running CSS animation asks RmlUi for an update at every frame. A view nobody sees (hidden or occluded) has no
	// use for them: it updates at an idle pace, while a change or the window coming on screen still draws at once, and
	// a window that is seen keeps updating at the frame rate.
	void testHiddenAnimationIdles(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		auto component = makeComponent(_interfaces, _provider, "component_animation.rml");
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
		                                               styleMask:NSWindowStyleMaskBorderless
		                                                 backing:NSBackingStoreBuffered
		                                                   defer:NO];
		window.releasedWhenClosed = NO;	// never ordered in
		component->setSize(200, 100);
		check(component->attach((__bridge void*)window.contentView), "hidden animation: attaches to a window that is never shown");
		check(!component->isOnScreen(), "hidden animation: the window is not on screen");
		check(spinUntil([&] { return component->getRenderedFrameCount() >= 1; }, 2.0), "hidden animation: the first frame is drawn");
		spinFor(1.0);	// the 3 settling updates and the first idle period pass
		const auto updates = component->getUpdateCount();
		const auto frames = component->getRenderedFrameCount();
		spinFor(1.0);
		const auto idleUpdates = component->getUpdateCount() - updates;
		// 1 s at the idle pace is 2 updates; the unfixed pace is a frame time (several hundred)
		check(idleUpdates <= 4, "hidden animation: an idle hidden view updates at the idle pace, at most 4 per second (" + std::to_string(idleUpdates) + ")");
		check(component->getRenderedFrameCount() == frames, "hidden animation: and draws nothing");

		// a change is not held back by the idle pace
		if (auto* box = component->getDocument()->GetElementById("box"))
			box->SetProperty("width", "50px");
		component->enqueueUpdate();
		const auto t0 = std::chrono::steady_clock::now();
		const bool drawn = spinUntil([&] { return component->getRenderedFrameCount() > frames; }, 2.0);
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		check(drawn && ms < 200.0, "hidden animation: a change is drawn at once (" + std::to_string(static_cast<int>(ms)) + " ms)");

		component->detach();
		component.reset();
		[window close];
	}

	// A view that is seen and idle presents nothing: the document is rendered on the idle tick and the frame, equal to
	// the one on screen, is dropped. A change is presented at once (the control), and the idle tick keeps running.
	void testSeenIdlePresentsNothing(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		auto component = makeComponent(_interfaces, _provider, "component_box.rml");
		NSWindow* window = makeWindow(200, 100);
		component->setSize(200, 100);
		check(component->attach((__bridge void*)window.contentView), "seen idle: attaches");
		if (!spinUntil([&] { return component->isOnScreen(); }, 2.0))
		{
			skip("seen idle: the window does not come on screen on this host: " + describeWindow(window));
			component->detach();
			component.reset();
			[window close];
			return;
		}
		spinFor(1.5);	// the settling updates and the first frames
		const auto updates = component->getUpdateCount();
		const auto frames = component->getRenderedFrameCount();
		spinFor(2.0);
		const auto idleUpdates = component->getUpdateCount() - updates;
		check(idleUpdates >= 3, "seen idle control: the idle tick keeps updating the document (" + std::to_string(idleUpdates) + " updates in 2 s)");
		check(idleUpdates <= 20, "seen idle: at the idle pace, not the frame rate (" + std::to_string(idleUpdates) + " updates in 2 s)");
		check(component->getRenderedFrameCount() == frames, "seen idle: nothing is presented (" + std::to_string(component->getRenderedFrameCount() - frames) + " frames in 2 s)");

		if (auto* box = component->getDocument()->GetElementById("box"))
			box->SetProperty("width", "50px");
		component->enqueueUpdate();
		const auto t0 = std::chrono::steady_clock::now();
		check(spinUntil([&] { return component->getRenderedFrameCount() > frames; }, 2.0), "seen idle control: a change is presented");
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		check(ms < 200.0, "seen idle control: and at once (" + std::to_string(static_cast<int>(ms)) + " ms)");

		// a change made without asking for an update is found by the idle tick
		spinFor(1.0);
		const auto frames2 = component->getRenderedFrameCount();
		if (auto* box = component->getDocument()->GetElementById("box"))
			box->SetProperty("width", "80px");
		check(spinUntil([&] { return component->getRenderedFrameCount() > frames2; }, 1.5), "seen idle: a change nobody asked an update for is presented within the idle tick");
		spinFor(1.0);
		const auto settled = component->getRenderedFrameCount();
		spinFor(2.0);
		check(component->getRenderedFrameCount() == settled, "seen idle: and idle again after it");

		component->detach();
		component.reset();
		[window close];
	}

	// Content changed by code that asks for no update (a skin script, a device callback, a data model write) is told to
	// the component by the RmlUi context, which requests the update at once. The control leaves the callback unset: the
	// same change then waits for the idle update. One row for each way the document is dirtied.
	void testChangeWithoutRequest(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider, const bool _callback)
	{
		setenv("GM_PULP_CONTENT_CALLBACK", _callback ? "1" : "0", 1);
		auto component = makeComponent(_interfaces, _provider, "component_change.rml");
		unsetenv("GM_PULP_CONTENT_CALLBACK");
		const std::string label = _callback ? "unrequested change: " : "unrequested change control (callback unset): ";
		// a window that is never ordered in: a hidden view takes a change the same way, and it waits for its idle update
		// (half a second) when nothing requests one. The update count is the measure: a frame equal to the one before is
		// dropped, whatever the change drew
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
		window.releasedWhenClosed = NO;
		component->setSize(200, 100);
		check(component->attach((__bridge void*)window.contentView), label + "attaches");
		spinFor(1.5);
		const struct { const char* name; std::function<void(Rml::Element*, Rml::Element*, int)> change; } kinds[] = {
			{"a property", [](Rml::Element* box, Rml::Element*, int i) { box->SetProperty("width", i % 2 ? "50px" : "80px"); }},
			{"a class", [](Rml::Element* box, Rml::Element*, int i) { box->SetClass("alt", i % 2 == 0); }},
			{"a pseudo-class", [](Rml::Element* box, Rml::Element*, int i) { box->SetPseudoClass("checked", i % 2 == 0); }},
			{"a text", [](Rml::Element*, Rml::Element* label, int i) { label->SetInnerRML(i % 2 ? "b" : "a"); }},
			{"an attribute", [](Rml::Element* box, Rml::Element*, int i) { box->SetAttribute("style", i % 2 ? "width: 60px" : "width: 90px"); }},
		};
		for (const auto& kind : kinds)
		{
			std::vector<double> ms;
			for (int i = 0; i < 4; ++i)
			{
				spinFor(0.13 + 0.037 * i);	// each change from a quiet state, at another phase of the idle tick
				const auto updates = component->getUpdateCount();
				const auto t0 = std::chrono::steady_clock::now();
				kind.change(component->getDocument()->GetElementById("box"), component->getDocument()->GetElementById("label"), i);
				ms.push_back(spinUntil([&] { return component->getUpdateCount() > updates; }, 1.0)
					? std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() : 1000.0);
			}
			std::sort(ms.begin(), ms.end());
			const double worst = ms.back();
			if (_callback)
				check(worst < 100.0, label + kind.name + " is taken by an update within a few frames, worst of 4 (" + std::to_string(static_cast<int>(worst)) + " ms)");
			else
				check(worst > 150.0, label + kind.name + " waits for the idle update, worst of 4 (" + std::to_string(static_cast<int>(worst)) + " ms)");
		}
		component->detach();
		component.reset();
		[window close];
	}

	// the control of the test above: the same document in a window that is on screen keeps updating at the frame rate,
	// so the idle pace is the hidden view's, not a document that stopped animating
	void testSeenAnimationUpdates(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		auto component = makeComponent(_interfaces, _provider, "component_animation.rml");
		NSWindow* window = makeWindow(200, 100);
		component->setSize(200, 100);
		check(component->attach((__bridge void*)window.contentView), "seen animation: attaches");
		if (!spinUntil([&] { return component->isOnScreen(); }, 2.0))
		{
			skip("seen animation: the window does not come on screen on this host: " + describeWindow(window));
			component->detach();
			component.reset();
			[window close];
			return;
		}
		spinFor(1.0);
		const auto updates = component->getUpdateCount();
		spinFor(1.0);
		const auto seen = component->getUpdateCount() - updates;
		const double rate = window.screen ? static_cast<double>(window.screen.maximumFramesPerSecond) : 60.0;
		// the screen's refresh rate bounds it from above; the unpaced pump ran at the timer's 1 ms
		check(seen >= 20 && seen <= rate * 1.25, "seen animation: an animating document in a visible window updates at the display rate, 20 to " + std::to_string(static_cast<int>(rate * 1.25)) + " per second (" + std::to_string(seen) + ")");
		// and every update of it is a frame that differs, so it is presented: the animation stays smooth
		const auto frames0 = component->getRenderedFrameCount();
		spinFor(1.0);
		const auto seenFrames = component->getRenderedFrameCount() - frames0;
		check(seenFrames >= 20 && seenFrames <= rate * 1.25, "seen animation: its frames are presented at the display rate, 20 to " + std::to_string(static_cast<int>(rate * 1.25)) + " per second (" + std::to_string(seenFrames) + ")");
		component->detach();
		component.reset();
		[window close];
	}

	// An editor that opens while its window is not on screen (covered by another app, or not yet shown) draws at once
	// when the window comes on screen, on the host's visibility report, rather than at the next idle tick
	void testUncoveredDraws(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		auto component = makeComponent(_interfaces, _provider, "component_box.rml");
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(NSScreen.mainScreen.visibleFrame.origin.x + 40, NSScreen.mainScreen.visibleFrame.origin.y + 40, 200, 100)
		                                               styleMask:NSWindowStyleMaskBorderless
		                                                 backing:NSBackingStoreBuffered
		                                                   defer:NO];
		window.releasedWhenClosed = NO;
		window.level = NSFloatingWindowLevel;
		component->setSize(200, 100);
		check(component->attach((__bridge void*)window.contentView), "uncovered: attaches while the window is not on screen");
		spinUntil([&] { return component->getRenderedFrameCount() >= 1; }, 2.0);
		spinFor(1.0);	// settled and idle: nothing more is drawn while hidden
		const auto before = component->getRenderedFrameCount();
		[window orderFrontRegardless];
		if (!spinUntil([&] { return component->isOnScreen(); }, 2.0))
		{
			skip("uncovered: the window does not come on screen on this host: " + describeWindow(window));
			component->detach();
			component.reset();
			[window close];
			return;
		}
		// the host's report, as the editor session makes it when its view comes on screen
		const auto t0 = CFAbsoluteTimeGetCurrent();
		component->visibilityChanged();
		const bool drawn = spinUntil([&] { return component->getRenderedFrameCount() > before; }, 1.0);
		const double ms = (CFAbsoluteTimeGetCurrent() - t0) * 1e3;
		check(drawn && ms <= 34.0, "uncovered: a frame is drawn within 2 frame times of the window coming on screen (" + std::to_string(static_cast<int>(ms)) + " ms)");

		component->detach();
		component.reset();
		[window close];
	}

	void testDpRatio(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		auto component = makeComponent(_interfaces, _provider, "component_text.rml");
		check(component->getDocumentSize() == Rml::Vector2i(2275, 1197), "dp ratio: document 2275x1197 at creation");

		// not attached: rendering scale 1, the 1x case
		component->setSize(1137, 598);
		checkDpRatio(*component, 1137, "dp ratio 1x");
		check(std::floor(28.0f * 1137.0f / 2275.0f) != 28.0f, "dp ratio 1x control: a ratio of 1 would give a 28 px face");

		NSWindow* window = makeWindow(1137, 598);
		component->attach((__bridge void*)window.contentView);
		spinUntil([&] { return component->isOnScreen(); }, 2.0);
		const float scale = component->getOpenGLRenderingScale();
		component->resized();
		const int renderWidth = static_cast<int>(1137 * static_cast<double>(scale));
		checkDpRatio(*component, renderWidth, "dp ratio at backing scale " + std::to_string(scale));
		if (scale == 2.0f)
			check(std::floor(28.0f * renderWidth / 2275.0f) == 27.0f, "dp ratio 2x: the original's 27 px face for 28dp text");

		component->detach();
		component.reset();
		[window close];
	}
	// EL-canvas: a <canvas> element whose Lua paint function draws fixture/canvas_paint.lua,
	// read back through the editor's screenshot (so the texture upload, the premultiply rule
	// and the quad count too) and compared, over the element's box, with the original build's
	// render of the same script. The canvas is sized in px, so its box and its texture are
	// both 200x120 render pixels at any backing scale and compare 1:1, with no resampling.
	// Pixels differ when a channel differs by more than 16; at most 1 % may (the canvas
	// tests' anti-aliasing allowance). Control: the script moved 1 px right, repainted.
	void testElCanvas(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		constexpr int w = 200, h = 120;
		uint32_t refSize = 0;
		const auto* ref = reinterpret_cast<const uint8_t*>(_provider.getResourceByFilename("canvas_el_reference.rgba", refSize));
		check(ref && refSize == static_cast<uint32_t>(w * h * 4), "EL-canvas: the JUCE reference is 200x120 RGBA");

		auto* L = _interfaces.getCoreInstance().lua_state;
		lua_pushinteger(L, 0);
		lua_setglobal(L, "canvasOffset");

		auto component = makeComponent(_interfaces, _provider, "canvas_el.rml");
		auto* doc = component->getDocument();
		auto* canvas = doc ? dynamic_cast<juceRmlUi::ElemCanvas*>(doc->GetElementById("canvas")) : nullptr;
		check(canvas != nullptr, "EL-canvas: the document's <canvas> is a canvas element");

		NSWindow* window = makeWindow(w, h);
		component->setSize(w, h);
		check(component->attach((__bridge void*)window.contentView), "EL-canvas: the editor attaches to the window's view");

		if (!canvas || !ref || !spinUntil([&] { return component->isOnScreen(); }, 2.0))
		{
			skip("EL-canvas pixel checks: the window is not on screen on this host (locked or headless session, display asleep, or occluded): " + describeWindow(window));
			component->detach();
			component.reset();
			[window close];
			return;
		}
		spinFor(0.3);

		const auto offset = canvas->GetAbsoluteOffset(Rml::BoxArea::Content);
		const auto size = canvas->GetBox().GetSize(Rml::BoxArea::Content);
		const int x0 = static_cast<int>(std::lround(offset.x)), y0 = static_cast<int>(std::lround(offset.y));
		check(std::lround(size.x) == w && std::lround(size.y) == h, "EL-canvas: the canvas box is 200x120 render pixels (" + std::to_string(size.x) + "x" + std::to_string(size.y) + ")");

		// share of the box's pixels more than 16 levels from the reference (BGRA screenshot)
		const auto diffShare = [&](const juceRmlUi::RmlImage& _shot) -> double
		{
			if (_shot.width < static_cast<uint32_t>(x0 + w) || _shot.height < static_cast<uint32_t>(y0 + h))
				return 1.0;
			int over = 0;
			for (int y = 0; y < h; ++y)
			{
				for (int x = 0; x < w; ++x)
				{
					const auto* s = &_shot.pixels[(static_cast<size_t>(y0 + y) * _shot.width + (x0 + x)) * 4];
					const auto* r = &ref[(static_cast<size_t>(y) * w + x) * 4];
					const int d = std::max({ std::abs(s[2] - r[0]), std::abs(s[1] - r[1]), std::abs(s[0] - r[2]) });
					if (d > 16)
						++over;
				}
			}
			return static_cast<double>(over) / (w * h);
		};

		const auto shoot = [&](juceRmlUi::RmlImage& _shot)
		{
			bool got = false;
			return component->takeScreenshot([&](const juceRmlUi::RmlImage& _image) { _shot = _image; got = true; }) && spinUntil([&] { return got; });
		};

		juceRmlUi::RmlImage shot;
		check(shoot(shot), "EL-canvas: screenshot delivered");
		const auto ours = diffShare(shot);
		check(ours <= 0.01, "EL-canvas: the element's pixels match the JUCE build's render, 1:1 at any backing scale (share over 16 levels " + std::to_string(ours) + " <= 0.01)");

		lua_pushinteger(L, 1);
		lua_setglobal(L, "canvasOffset");
		canvas->repaint();
		spinFor(0.3);
		juceRmlUi::RmlImage moved;
		check(shoot(moved), "EL-canvas control: screenshot delivered");
		const auto control = diffShare(moved);
		check(control > 0.01, "EL-canvas control: the script moved 1 px reads above the threshold (" + std::to_string(control) + " > 0.01)");

		lua_pushinteger(L, 0);
		lua_setglobal(L, "canvasOffset");
		component->detach();
		component.reset();
		[window close];
	}
}

namespace
{
	NSWindow* makeHiddenWindow()
	{
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
		                                               styleMask:NSWindowStyleMaskBorderless
		                                                 backing:NSBackingStoreBuffered
		                                                   defer:NO];
		window.releasedWhenClosed = NO;	// never ordered in
		return window;
	}

	// invalidate(): the host's view is gone or going. The component stops and drops its parent without touching
	// it, so the surface view stays where it is; detach() is the control that does remove it. Invalidation is final
	// (the SDK surface refuses attach after invalidate), so the editor is destroyed next. A parent released before the
	// call must not crash.
	void testInvalidate(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		{
			auto component = makeComponent(_interfaces, _provider, "component_box.rml");
			component->setSize(200, 100);
			NSWindow* a = makeHiddenWindow();
			const auto before = a.contentView.subviews.count;
			check(component->attach((__bridge void*)a.contentView), "invalidate: attaches to a parent");
			const auto attached = a.contentView.subviews.count;
			check(attached == before + 1, "invalidate: the surface view is in the parent after attach");
			component->invalidate();
			check(a.contentView.subviews.count == attached, "invalidate: the parent is not touched (the surface view is not removed)");
			spinFor(0.2);
			check(!component->isOnScreen(), "invalidate: nothing renders after invalidate");
			NSWindow* b = makeHiddenWindow();
			check(!component->attach((__bridge void*)b.contentView), "invalidate: final, the component does not attach again");
			component.reset();
			[a close];
			[a release];
			[b close];
			[b release];
		}
		{
			auto component = makeComponent(_interfaces, _provider, "component_box.rml");
			component->setSize(200, 100);
			NSWindow* b = makeHiddenWindow();
			check(component->attach((__bridge void*)b.contentView), "invalidate control: a second component attaches");
			const auto withSurface = b.contentView.subviews.count;
			component->detach();
			check(b.contentView.subviews.count == withSurface - 1, "invalidate control: detach removes the surface view from the parent");
			component.reset();
			[b close];
			[b release];
		}
		{
			auto component = makeComponent(_interfaces, _provider, "component_box.rml");
			component->setSize(200, 100);
			NSWindow* c = makeHiddenWindow();
			check(component->attach((__bridge void*)c.contentView), "invalidate: attaches to a parent that is then released");
			[c close];
			[c release];
			c = nil;
			component->invalidate();
			check(true, "invalidate: a parent released before the call does not crash");
			component.reset();
			check(true, "invalidate: the component is destroyed after invalidate without touching the released parent");
		}
	}
}

namespace
{
	// a frame presented at the drawable size from before a resize stays owed while the layer has not taken the new
	// size: here it takes 20 frames (333 ms at 60 Hz), longer than any small retry count; a layer that never takes
	// it is given up on after the time bound, and a later mismatch is owed again
	// The hold's decisions, step by step: from a document size change on, frames are held while the view's aspect
	// differs from the document's, up to a time bound; with no size change nothing is held.
	void testResizeHoldGate()
	{
		using juceRmlUi::ResizeHold;
		check(!ResizeHold::mismatch(200, 150, 400, 300) && !ResizeHold::mismatch(1351, 586, 2702, 1172),
			"resize-hold: a render size with the document's aspect matches (scaled, and Jade's tall size at 2x)");
		check(ResizeHold::mismatch(1351, 586, 2702, 950) && ResizeHold::mismatch(1351, 475, 2702, 1172),
			"resize-hold control: Jade's tall document in the short view, and the short one in the tall view, do not");
		check(!ResizeHold::mismatch(1351, 586, 2702, 1171), "resize-hold: a pixel of rounding is not a mismatch");

		constexpr double Frame = 1.0 / 60.0;
		ResizeHold hold;
		double t = 10.0;
		check(!hold.held(true, t), "resize-hold: without a document size change nothing is held, whatever the sizes");
		hold.documentResized(t);
		int held = 0;
		for (int i = 0; i < 10; ++i, t += Frame)
			held += hold.held(true, t) ? 1 : 0;
		check(held == 10, "resize-hold: every frame before the host resizes is held (" + std::to_string(held) + "/10)");
		check(!hold.held(false, t) && !hold.held(true, t + Frame), "resize-hold: once the sizes match the hold ends, and a later mismatch is not held");

		hold.documentResized(t);
		int heldLong = 0, heldAfterBound = 0;
		const double start = t;
		for (int i = 0; i < 60; ++i, t += Frame)
		{
			const bool h = hold.held(true, t);
			heldLong += h ? 1 : 0;
			if (t - start >= ResizeHold::MaxSeconds)
				heldAfterBound += h ? 1 : 0;
		}
		check(heldLong >= 29 && heldLong <= 31 && heldAfterBound == 0, "resize-hold: a host that refuses the size holds frames for the bound only (" +
			std::to_string(heldLong) + " of 60, " + std::to_string(heldAfterBound) + " after it)");
	}

	// A skin that changes its own size (Jade's editor and browser pages are taller than its main page) in the fixed
	// window mode: the host gives the view the new size from the main thread, a frame or more later. No frame of the
	// new layout may be presented into the old size in between (it would be cut off, or show an empty band); the first
	// frame presented is at the new size. A host that refuses the size still gets a frame after a bound.
	void testSkinResizePresentsNoMismatchedFrame(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider)
	{
		auto component = makeComponent(_interfaces, _provider, "component_resize.rml");
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
		                                               styleMask:NSWindowStyleMaskBorderless
		                                                 backing:NSBackingStoreBuffered
		                                                   defer:NO];
		window.releasedWhenClosed = NO;	// never ordered in
		check(!component->isFreeWindowMode(), "skin resize: the component is in the fixed window mode");
		check(component->getDocumentSize() == Rml::Vector2i(200, 100), "skin resize: the document starts at 200x100");
		component->setSize(200, 100);
		check(component->attach((__bridge void*)window.contentView), "skin resize: attaches to a window that is never shown");
		check(spinUntil([&] { return component->getRenderedFrameCount() >= 1; }, 2.0), "skin resize: the first frame is drawn");
		spinFor(0.5);

		struct Presented
		{
			std::mutex mutex;
			std::vector<std::pair<int, int>> sizes;
			size_t count() { std::scoped_lock l(mutex); return sizes.size(); }
			std::vector<std::pair<int, int>> take() { std::scoped_lock l(mutex); auto r = sizes; sizes.clear(); return r; }
		};
		auto presented = std::make_shared<Presented>();
		component->setPresentObserver([presented](const int _w, const int _h) { std::scoped_lock l(presented->mutex); presented->sizes.emplace_back(_w, _h); });
		int sizeEvents = 0;
		uint64_t warmAtEvent = 0;
		std::chrono::steady_clock::time_point eventAt;
		const auto listener = component->evDocumentSizeChanged.addListener([&](juceRmlUi::RmlComponent* _c)
		{
			++sizeEvents;
			warmAtEvent = _c->getWarmFrameCount();
			eventAt = std::chrono::steady_clock::now();
		});
		auto describe = [](const std::vector<std::pair<int, int>>& _s)
		{
			std::string r;
			for (const auto& [w, h] : _s)
				r += (r.empty() ? "" : " ") + std::to_string(w) + "x" + std::to_string(h);
			return r.empty() ? std::string("none") : r;
		};
		auto* body = component->getDocument();
		auto* box = body->GetElementById("box");

		// control: a change that keeps the size is presented at once, so "nothing presented" below is not a view that
		// presents nothing
		presented->take();
		box->SetProperty("width", "50dp");
		component->enqueueUpdate();
		check(spinUntil([&] { return presented->count() > 0; }, 0.3), "skin resize control: a change of the same size is presented within 0.3 s");
		spinFor(0.3);
		presented->take();

		// the skin grows and shows an image it did not show before: the host hears of it once the new layout was drawn
		// unseen (its texture made), and resizes 0.1 s later, well inside the hold's bound so a loaded machine cannot run
		// the bound out first
		const auto warmBefore = component->getWarmFrameCount();
		const auto grow = std::chrono::steady_clock::now();
		body->SetClass("tall", true);
		component->enqueueUpdate();
		check(spinUntil([&] { return sizeEvents == 1; }, 2.0), "skin resize: the size change reaches the host (evDocumentSizeChanged)");
		check(warmAtEvent > warmBefore, "skin resize: the new layout was drawn unseen before the host was told (" + std::to_string(warmAtEvent - warmBefore) + " unseen frame(s))");
		const double told = std::chrono::duration<double>(eventAt - grow).count();
		check(told < juceRmlUi::SizeChangePost::MaxSeconds + 0.2, "skin resize: the host is told within the bound of the unseen draw (" + std::to_string(static_cast<int>(told * 1000)) + " ms)");
		check(component->getDocumentSize() == Rml::Vector2i(200, 150), "skin resize: the document is 200x150 now");
		spinFor(0.1);
		const auto early = presented->take();
		check(early.empty(), "skin resize: no frame of the new layout is presented into the old size before the host resizes (" + describe(early) + ")");
		component->setSize(200, 150);
		check(spinUntil([&] { return presented->count() > 0; }, 1.0), "skin resize: a frame follows the host's resize");
		spinFor(0.2);
		const auto after = presented->take();
		bool allFit = !after.empty();
		for (const auto& [w, h] : after)
			allFit = allFit && !juceRmlUi::ResizeHold::mismatch(200, 150, w, h);
		check(allFit, "skin resize: every frame presented after it, the first among them, is at the new size (" + describe(after) + ")");

		// the skin shrinks and the host refuses: the frame is held for the bound, then drawn anyway
		const auto shrink = std::chrono::steady_clock::now();
		body->SetClass("tall", false);
		component->enqueueUpdate();
		const bool drawn = spinUntil([&] { return presented->count() > 0; }, 2.0);
		const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - shrink).count();
		check(drawn && waited >= juceRmlUi::ResizeHold::MaxSeconds * 0.8 && waited < juceRmlUi::ResizeHold::MaxSeconds + 0.5,
			"skin resize: a host that refuses the size gets the frame after the bound, the editor does not freeze (" + std::to_string(static_cast<int>(waited * 1000)) + " ms)");
		spinFor(0.2);
		presented->take();
		box->SetProperty("width", "60dp");
		component->enqueueUpdate();
		check(spinUntil([&] { return presented->count() > 0; }, 0.3), "skin resize: after the bound, changes are presented at once again");

		component->evDocumentSizeChanged.removeListener(listener);
		component->setPresentObserver({});
		component->detach();
		component.reset();
		[window close];
	}

	// When the host is told of a skin's own size change: once the unseen draw is done, or at the bound, once.
	void testSizeChangePostGate()
	{
		using juceRmlUi::SizeChangePost;
		SizeChangePost post;
		check(!post.pending() && !post.due(true, 1.0), "size-post: nothing pending, nothing due");
		post.begin(10.0);
		check(post.pending() && !post.due(false, 10.05), "size-post: not due while the unseen draw runs, within the bound");
		check(post.due(true, 10.06) && !post.pending() && !post.due(true, 10.07), "size-post: due once when the draw is done, then nothing");
		post.begin(20.0);
		check(!post.due(false, 20.0 + SizeChangePost::MaxSeconds * 0.9) && post.due(false, 20.0 + SizeChangePost::MaxSeconds * 1.01),
			"size-post: a draw that never finishes keeps the host waiting for the bound only");
	}

	void testPresentRetry()
	{
		constexpr double Frame = 1.0 / 60.0;
		juceRmlUi::PresentRetry retry;
		double t = 10.0;
		int owedWhileStale = 0;
		for (int i = 0; i < 20; ++i, t += Frame)
			owedWhileStale += retry.owed(true, t) ? 1 : 0;
		check(owedWhileStale == 20, "present-retry: every frame of a 20-frame delay of the drawable is owed (" + std::to_string(owedWhileStale) + "/20)");
		check(!retry.owed(false, t), "present-retry: once the presented size matches, nothing more is owed");
		t += 1.0;
		int owedLong = 0, owedAfterBound = 0;
		for (int i = 0; i < 90; ++i, t += Frame)
		{
			const bool o = retry.owed(true, t);
			owedLong += o ? 1 : 0;
			if (i * Frame >= juceRmlUi::PresentRetry::MaxSeconds + Frame)
				owedAfterBound += o ? 1 : 0;
		}
		check(owedLong >= 59 && owedLong <= 61 && owedAfterBound == 0, "present-retry: a layer that never takes the size is owed frames for the bound only (" +
			std::to_string(owedLong) + " frames of 90, " + std::to_string(owedAfterBound) + " after it)");
		check(!retry.owed(false, t) && retry.owed(true, t + Frame), "present-retry: a new mismatch after a match is owed again");
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc < 2)
	{
		std::fprintf(stderr, "usage: %s <fixture directory>\n", _argv[0]);
		return 2;
	}
	@autoreleasepool
	{
		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
		[NSApp finishLaunching];
		// a fixture that loads with RmlUi warnings reports them in a message box: recorded, never shown
		genericUI::MessageBox::setHeadless(true);

		// the fixtures, plus any further directories (a font: the text input needs one)
		std::vector<std::string> dirs;
		for (int i = 1; i < _argc; ++i)
			dirs.emplace_back(_argv[i]);
		DirectoryProvider provider(dirs);
		// the lane's one way to create the interfaces: hardened Lua (B5, B6)
		auto interfacesPtr = juceRmlUi::createRmlInterfaces(provider);
		auto& interfaces = *interfacesPtr;

		// PULP_RML_COMPONENT_TEST_ONLY=hidden runs only the tests whose windows are never ordered in (nothing
		// appears on screen), for hosts where on-screen test runs are gated
		const char* only = std::getenv("PULP_RML_COMPONENT_TEST_ONLY");
		const bool hiddenOnly = only && std::string(only) == "hidden";
		if (only && std::string(only) == "uncovered")
		{
			testUncoveredDraws(interfaces, provider);
			std::printf("the uncovered-window test only (PULP_RML_COMPONENT_TEST_ONLY=uncovered: one window ordered in)\n");
		}
		else if (hiddenOnly)
		{
			testPresentRetry();
			testResizeHoldGate();
			testSizeChangePostGate();
			testClickBeforeFirstRender(interfaces, provider);
			testHiddenFrames(interfaces, provider);
			testSkinResizePresentsNoMismatchedFrame(interfaces, provider);
			testHiddenAnimationIdles(interfaces, provider);
			testRendererReplaced(interfaces, provider);
			testInvalidate(interfaces, provider);
			std::printf("hidden-window tests only (PULP_RML_COMPONENT_TEST_ONLY=hidden)\n");
		}
		else
		{
			testPresentRetry();
			testResizeHoldGate();
			testSizeChangePostGate();
			testDrawsTheDocument(interfaces, provider);
			testFrameEvent(interfaces, provider, "component_frame.rml", true);
			testFrameEvent(interfaces, provider, "component_box.rml", false);
			testClickBeforeFirstRender(interfaces, provider);
			testHiddenFrames(interfaces, provider);
			testSkinResizePresentsNoMismatchedFrame(interfaces, provider);
			testHiddenAnimationIdles(interfaces, provider);
			testSeenAnimationUpdates(interfaces, provider);
			testSeenIdlePresentsNothing(interfaces, provider);
			testChangeWithoutRequest(interfaces, provider, true);
			testChangeWithoutRequest(interfaces, provider, false);
			testRendererReplaced(interfaces, provider);
			testInvalidate(interfaces, provider);
			testUncoveredDraws(interfaces, provider);
			testInput(interfaces, provider);
			testDpRatio(interfaces, provider);
			testElCanvas(interfaces, provider);
		}
	}
	std::printf("%s: %d failure(s), %d skipped\n", g_failures ? "FAILED" : "OK", g_failures, g_skipped);
	return g_failures ? 1 : 0;
}
