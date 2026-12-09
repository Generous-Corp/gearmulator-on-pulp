// Offscreen PNGs of a product's Pulp-lane editor, for people to look at (not a test): the editor's own renderer
// readback (RmlComponent::takeScreenshot), in a borderless window that is never ordered in, so nothing appears on
// screen. Captures every page of the skin's top-level tab groups, at GUI scale 100 % and at the
// skin's native scale (the document's own size, 100 / root scale). Data under a temporary TUS_DATA_FOLDER, dialogs
// recorded. Usage: <exe> <output folder> [suffix]; files are <product>-<skin>-<scale>-<page>-<suffix>.png.

#include "editorWindowPulp.h"
#include "configPulp.h"
#include "pulpMessageBox.h"

#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"
#include "juceRmlUi/juceRmlComponent.h"

#if GM_PULP_CAPTURE_GL3
#include "pulpGl3Backend.h"
#endif

#include "RmlUi/Core/Element.h"
#include "RmlUi/Core/ElementDocument.h"

#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();

namespace
{
	void spin(const double _seconds)
	{
		const auto end = CFAbsoluteTimeGetCurrent() + _seconds;
		while (CFAbsoluteTimeGetCurrent() < end)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, true);
	}

	bool spinUntil(const std::function<bool()>& _done, const double _seconds)
	{
		const auto end = CFAbsoluteTimeGetCurrent() + _seconds;
		while (!_done() && CFAbsoluteTimeGetCurrent() < end)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, true);
		return _done();
	}

	bool writePng(const juceRmlUi::RmlImage& _image, const std::string& _path)
	{
		if (_image.width == 0 || _image.height == 0 || _image.pixels.size() < size_t(_image.width) * _image.height * 4)
			return false;
		CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
		CGDataProviderRef dp = CGDataProviderCreateWithData(nullptr, _image.pixels.data(), _image.pixels.size(), nullptr);
		// the renderer reads back BGRA, premultiplied
		CGImageRef img = CGImageCreate(_image.width, _image.height, 8, 32, size_t(_image.width) * 4, cs,
			kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little, dp, nullptr, false, kCGRenderingIntentDefault);
		CFStringRef pathRef = CFStringCreateWithCString(nullptr, _path.c_str(), kCFStringEncodingUTF8);
		CFURLRef url = CFURLCreateWithFileSystemPath(nullptr, pathRef, kCFURLPOSIXPathStyle, false);
		CGImageDestinationRef dst = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
		bool ok = false;
		if (dst && img)
		{
			CGImageDestinationAddImage(dst, img, nullptr);
			ok = CGImageDestinationFinalize(dst);
		}
		if (dst) CFRelease(dst);
		CFRelease(url);
		CFRelease(pathRef);
		if (img) CGImageRelease(img);
		CGDataProviderRelease(dp);
		CGColorSpaceRelease(cs);
		return ok;
	}

	std::string clean(std::string _s)
	{
		for (auto& c : _s)
			if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-')
				c = '_';
		return _s;
	}

	// the buttons of the top-level tab groups, by group, in tab order
	std::map<std::string, std::map<int, Rml::Element*>> tabButtons(Rml::Element* _root)
	{
		std::map<std::string, std::map<int, Rml::Element*>> out;
		std::function<void(Rml::Element*)> walk = [&](Rml::Element* _e)
		{
			const auto group = _e->GetAttribute<Rml::String>("tabgroup", "");
			const auto button = _e->GetAttribute<Rml::String>("tabbutton", "");
			if (!group.empty() && !button.empty() && (group == "pages" || group == "main" || group == "Root"))
				out[group].emplace(std::atoi(button.c_str()), _e);	// first button of an index wins
			for (int i = 0; i < _e->GetNumChildren(); ++i)
				walk(_e->GetChild(i));
		};
		walk(_root);
		return out;
	}

	int g_written = 0, g_failed = 0;

	void capture(juceRmlUi::RmlComponent& _rml, const std::string& _path)
	{
		juceRmlUi::RmlImage shot;
		bool got = false;
		const bool asked = _rml.takeScreenshot([&](const juceRmlUi::RmlImage& _image) { shot = _image; got = true; });
		const bool ok = asked && spinUntil([&] { return got; }, 5.0) && writePng(shot, _path);
		std::printf("%s %s %ux%u\n", ok ? "CAPTURE" : "CAPTURE_FAILED", _path.c_str(), shot.width, shot.height);
		(ok ? g_written : g_failed)++;
	}

	void captureAll(jucePluginEditorLib::Processor& _processor, const std::string& _dir, const std::string& _scaleName, const std::string& _suffix)
	{
		jucePluginEditorLib::EditorWindowPulp window(_processor);
		auto& state = window.getState();
		const auto size = window.getSize();
		NSWindow* host = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, size.width, size.height) styleMask:NSWindowStyleMaskBorderless
			backing:NSBackingStoreBuffered defer:NO];
		host.releasedWhenClosed = NO;	// never ordered in
		if (!window.attach((__bridge void*)host.contentView))
		{
			std::printf("CAPTURE_FAILED %s: the editor does not attach\n", _scaleName.c_str());
			++g_failed;
			[host close]; [host release];
			return;
		}
		spin(2.0);	// the renderer's first frames settle

		auto* rml = state.getUiRoot();
		auto* doc = state.getEditor() ? state.getEditor()->getDocument() : nullptr;
		const auto skin = clean(state.getCurrentSkin().displayName);
		const auto base = _dir + "/" + clean(GM_TEST_PRODUCT) + "-" + skin + "-" + _scaleName + "-";
		std::printf("WINDOW %s %dx%d logical, skin %dx%d, root scale %g, backing scale %g\n", _scaleName.c_str(), size.width, size.height,
			state.getWidth(), state.getHeight(), static_cast<double>(state.getRootScale()), host.backingScaleFactor);
		if (!rml || !doc)
		{
			std::printf("CAPTURE_FAILED %s: no editor\n", _scaleName.c_str());
			++g_failed;
		}
		else
		{
			// no capture of the page the editor opens on: two seconds after attach its first frames are still partly black
			// (measured 2026-11-13: 47-100 % black pixels), and each group's tab 0 is that page again, after the settle
			for (const auto& [group, buttons] : tabButtons(doc))
			{
				for (const auto& [index, button] : buttons)
				{
					Rml::Dictionary none;
					button->DispatchEvent(Rml::EventId::Click, none);
					spin(2.5);
					const auto id = button->GetId().empty() ? std::to_string(index) : std::to_string(index) + "-" + clean(button->GetId());
					capture(*rml, base + clean(group) + "-" + id + "-" + _suffix + ".png");
				}
			}
		}
		window.detach();
		[host close];
		[host release];
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc < 2)
	{
		std::fprintf(stderr, "usage: %s <output folder> [suffix]\n", _argv[0]);
		return 2;
	}
	const std::string outDir = _argv[1];
	const std::string suffix = _argc > 2 ? _argv[2] : "noROM";
	@autoreleasepool
	{
		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
		genericUI::MessageBox::setHeadless(true);

#if GM_PULP_CAPTURE_GL3
		// GM_PULP_CAPTURE_RENDERER=gl3: the same captures through the OpenGL 3 backend, offscreen, at the main screen's
		// backing scale (the scale the Metal captures get from the window)
		if (const char* r = std::getenv("GM_PULP_CAPTURE_RENDERER"); r && std::string(r) == "gl3")
		{
			juceRmlUi::Gl3OffscreenOptions options;
			options.scale = NSScreen.mainScreen ? NSScreen.mainScreen.backingScaleFactor : 1.0;
			juceRmlUi::setRenderBackendFactory([options] { return juceRmlUi::createGl3OffscreenBackend(options); });
			std::printf("renderer: gl3 offscreen, scale %g\n", options.scale);
		}
#endif

		namespace fs = std::filesystem;
		fs::create_directories(outDir);
		const auto root = fs::temp_directory_path() / ("pulpEditorCapture-" + std::to_string(::getpid()));
		fs::create_directories(root);
		setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
		const auto cfgPath = (root / "The Usual Suspects" / (std::string(GM_TEST_PRODUCT) + ".pulp") / "config" / (std::string(GM_TEST_PRODUCT) + ".xml")).string();
		{
			auto seed = jucePluginEditorLib::createConfigPulp(cfgPath);
			seed->setValue("disclaimerSeen", true);
			seed->saveIfNeeded();
		}

		{
			auto base = gmCreateProcessor();
			auto* processor = dynamic_cast<jucePluginEditorLib::Processor*>(base.get());
			if (!processor)
				return 1;
			captureAll(*processor, outDir, "scale100", suffix);

			// the skin's native scale: one document pixel per window point
			const auto rootScale = processor->getOrCreateEditorState().getRootScale();
			const auto native = rootScale > 0.0f ? static_cast<int>(std::lround(100.0 / rootScale)) : 100;
			if (native != 100)
			{
				processor->getConfig().setValue("scale", static_cast<double>(native));
				captureAll(*processor, outDir, "native" + std::to_string(native), suffix);
			}
			else
				std::printf("native scale is 100 %%: the scale100 captures are the native ones\n");
		}
		std::error_code ec;
		fs::remove_all(root, ec);
	}
	std::printf("%d written, %d failed\n", g_written, g_failed);
	return g_failed ? 1 : 0;
}
