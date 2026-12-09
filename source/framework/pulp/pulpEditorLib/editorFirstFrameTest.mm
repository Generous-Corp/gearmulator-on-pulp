// The first frame a product's editor renders is the whole page: it matches a later frame of the same
// page pixel for pixel (the limits png_compare.py uses: mean channel difference at most 2.0, at most
// 0.5 % of pixels off by more than 8). A renderer that loses draws in its first frame (a zero-sized
// scissor, a texture not yet uploaded) shows here as a mostly black first capture.
//
// Offscreen: the editor is attached to a borderless window that is never ordered in, so it renders
// only when a screenshot asks for a frame, and the first screenshot is the renderer's first frame.
// Data under a temporary TUS_DATA_FOLDER, no audio device. Exit 0 on success, 1 on a failure,
// 77 (skip) when the editor cannot attach (no Metal device).

#include "editorWindowPulp.h"
#include "configPulp.h"
#include "pulpMessageBox.h"

#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"
#include "juceRmlUi/juceRmlComponent.h"

#import <AppKit/AppKit.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include <unistd.h>

#ifndef GM_TEST_PRODUCT
#define GM_TEST_PRODUCT "NodalRed2x"
#endif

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

	bool shoot(juceRmlUi::RmlComponent& _rml, juceRmlUi::RmlImage& _shot)
	{
		bool got = false;
		return _rml.takeScreenshot([&](const juceRmlUi::RmlImage& _image) { _shot = _image; got = true; }) && spinUntil([&] { return got; }, 10.0) &&
			_shot.width > 0 && _shot.height > 0 && _shot.pixels.size() >= size_t(_shot.width) * _shot.height * 4;
	}

	// share of pixels whose three colour channels are all at most 8 (BGRA)
	double blackShare(const juceRmlUi::RmlImage& _image)
	{
		size_t black = 0;
		const size_t n = size_t(_image.width) * _image.height;
		for (size_t i = 0; i < n; ++i)
		{
			const auto* p = &_image.pixels[i * 4];
			black += p[0] <= 8 && p[1] <= 8 && p[2] <= 8;
		}
		return n ? 100.0 * double(black) / double(n) : 0.0;
	}
}

int main()
{
	namespace fs = std::filesystem;
	int result = 0;
	@autoreleasepool
	{
		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
		genericUI::MessageBox::setHeadless(true);

		const auto root = fs::temp_directory_path() / ("pulpEditorFirstFrameTest-" + std::to_string(::getpid()));
		fs::create_directories(root);
		setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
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
			const auto size = window.getSize();
			NSWindow* host = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, size.width, size.height) styleMask:NSWindowStyleMaskBorderless
				backing:NSBackingStoreBuffered defer:NO];
			host.releasedWhenClosed = NO;	// never ordered in

			if (!window.attach((__bridge void*)host.contentView))
			{
				std::printf("SKIP the editor does not attach (no Metal device?)\n");
				result = 77;
			}
			else
			{
				spin(2.0);	// the document loads and lays out; nothing renders while the window is off screen

				auto* rml = window.getState().getUiRoot();
				check(rml != nullptr, "the editor has an RmlUi root");

				juceRmlUi::RmlImage first, later;
				const bool gotFirst = rml && shoot(*rml, first);
				check(gotFirst, "the first frame is captured");
				spin(0.5);
				const bool gotLater = rml && shoot(*rml, later);
				check(gotLater, "a later frame is captured");

				if (gotFirst && gotLater)
				{
					check(first.width == later.width && first.height == later.height, "both frames have one size: " +
						std::to_string(first.width) + "x" + std::to_string(first.height));

					if (first.width == later.width && first.height == later.height)
					{
						double total = 0;
						size_t over = 0;
						const size_t n = size_t(first.width) * first.height;
						for (size_t i = 0; i < n; ++i)
						{
							int worst = 0;
							for (size_t c = 0; c < 3; ++c)
							{
								const int d = std::abs(int(first.pixels[i * 4 + c]) - int(later.pixels[i * 4 + c]));
								total += d;
								worst = std::max(worst, d);
							}
							over += worst > 8;
						}
						const double mean = total / (3.0 * double(n));
						const double share = 100.0 * double(over) / double(n);
						char line[256];
						std::snprintf(line, sizeof(line), "the first frame matches a later one: mean difference %.3f (limit 2.0), %.3f %% of pixels off by more than 8 (limit 0.5 %%); black %.1f %% first, %.1f %% later",
							mean, share, blackShare(first), blackShare(later));
						check(mean <= 2.0 && share <= 0.5, line);
					}
				}
				window.detach();
			}
			[host close];
			[host release];
		}

		std::error_code ec;
		fs::remove_all(root, ec);
	}
	if (result == 77)
		return 77;
	std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
	return g_failures ? 1 : 0;
}
