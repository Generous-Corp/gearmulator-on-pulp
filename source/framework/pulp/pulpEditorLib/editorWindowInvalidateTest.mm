// EditorWindowPulp::invalidate, the editor-host contract's "the host's view is gone or going": the window releases
// the view without touching it (the surface view stays in the parent), is final (attach refuses afterwards), stops
// naming the view as the dialogs' parent, and is destroyed without touching the parent. detach() is the control that
// does remove the surface view; a parent released before the call must not crash. JE-8086's processor and editor,
// windows never ordered in (nothing on screen), data under a temporary TUS_DATA_FOLDER, dialogs recorded.

#include "editorWindowPulp.h"
#include "configPulp.h"
#include "pulpMessageBox.h"

#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"

#import <AppKit/AppKit.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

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

	NSWindow* makeHiddenWindow()
	{
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 400, 300) styleMask:NSWindowStyleMaskBorderless
			backing:NSBackingStoreBuffered defer:NO];
		window.releasedWhenClosed = NO;	// never ordered in
		return window;
	}

	void spin(const double _seconds)
	{
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, _seconds, false);
	}
}

int main()
{
	@autoreleasepool
	{
		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
		[NSApp finishLaunching];
		genericUI::MessageBox::setHeadless(true);

		namespace fs = std::filesystem;
		const auto root = fs::temp_directory_path() / ("pulpEditorWindowInvalidateTest-" + std::to_string(::getpid()));
		fs::create_directories(root);
		setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
		{
			auto seed = jucePluginEditorLib::createConfigPulp((root / "The Usual Suspects" / (std::string(GM_TEST_PRODUCT) + ".pulp") / "config" / (std::string(GM_TEST_PRODUCT) + ".xml")).string());
			seed->setValue("disclaimerSeen", true);
			seed->saveIfNeeded();
		}

		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<jucePluginEditorLib::Processor*>(base.get());
		check(processor != nullptr, "gmCreateProcessor gives an editor processor");
		if (!processor)
			return 1;

		// invalidate: the parent is not touched, the window is final, and its destruction leaves the parent alone
		{
			NSWindow* a = makeHiddenWindow();
			NSWindow* b = makeHiddenWindow();
			const auto before = a.contentView.subviews.count;
			{
				jucePluginEditorLib::EditorWindowPulp window(*processor);
				check(window.attach((__bridge void*)a.contentView), "invalidate: the window attaches to a parent");
				const auto attached = a.contentView.subviews.count;
				check(attached == before + 1, "invalidate: the surface view is in the parent after attach");
				check(genericUI::pulpMessageBox::resolveParent(nullptr) != nullptr, "invalidate: dialogs go to the editor's view while attached");
				window.invalidate();
				check(a.contentView.subviews.count == attached, "invalidate: the parent is not touched (the surface view is not removed)");
				check(!window.isAttached() && window.isInvalidated(), "invalidate: the window is no longer attached");
				check(genericUI::pulpMessageBox::resolveParent(nullptr) == nullptr, "invalidate: dialogs no longer go to the released view");
				spin(0.2);
				check(!window.attach((__bridge void*)b.contentView), "invalidate: final, the window does not attach again");
				check(b.contentView.subviews.count == 0, "invalidate: nothing was added to the second parent");
			}
			check(a.contentView.subviews.count == before + 1, "invalidate: destroying the window afterwards does not touch the parent");
			[a close]; [a release];
			[b close]; [b release];
		}

		// the next window after an invalidated one: a new editor that attaches
		{
			NSWindow* e = makeHiddenWindow();
			{
				jucePluginEditorLib::EditorWindowPulp window(*processor);
				check(window.attach((__bridge void*)e.contentView), "reopen: a new window attaches after an invalidated one");
				check(e.contentView.subviews.count == 1, "reopen: its surface view is in the new parent");
				window.detach();
			}
			[e close]; [e release];
		}

		// control: detach removes the surface view from the parent
		{
			NSWindow* c = makeHiddenWindow();
			jucePluginEditorLib::EditorWindowPulp window(*processor);
			check(window.attach((__bridge void*)c.contentView), "control: a window attaches");
			const auto withSurface = c.contentView.subviews.count;
			window.detach();
			check(c.contentView.subviews.count == withSurface - 1, "control: detach removes the surface view from the parent");
			[c close]; [c release];
		}

		// a parent released before invalidate
		{
			NSWindow* d = makeHiddenWindow();
			{
				jucePluginEditorLib::EditorWindowPulp window(*processor);
				check(window.attach((__bridge void*)d.contentView), "released parent: the window attaches");
				[d close]; [d release]; d = nil;
				window.invalidate();
				check(true, "released parent: invalidate does not crash");
			}
			check(true, "released parent: the window is destroyed after invalidate without touching the released parent");
		}

		std::error_code ec;
		fs::remove_all(root, ec);
	}
	std::printf("%s\n", g_failures ? "FAILED" : "all ok");
	return g_failures ? 1 : 0;
}
