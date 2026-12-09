// Test and probe windows that nobody can see.
//
// Off screen is the default: with no variable set, every window is placed beyond all displays (the "beyond" mode below).
// GM_PULP_TEST_WINDOWS_ONSCREEN=1 shows windows where the test puts them (a run that has to be watched);
// GM_PULP_TEST_WINDOWS_OFFSCREEN=0 (or empty) does the same, and the other values below pick a mode explicitly.
//
// With GM_PULP_TEST_WINDOWS_OFFSCREEN=1 (or "invisible") in the environment, every NSWindow of the process that is
// ordered in is kept where its test put it but made fully transparent and click-through. It is still a real window on
// its screen: it has a window number, a backing store, that screen's backing scale, and counts as on screen and not
// occluded, so Metal presents into it, the checks that need an on-screen window run, and renderer read-backs are
// unchanged. Only the compositor shows nothing.
//
// GM_PULP_TEST_WINDOWS_OFFSCREEN=beyond places the window beyond every display instead (to the right of the union of the
// screens, relative placement between windows kept, frame constraint off). That window belongs to no screen
// (window.screen is nil), which every check of the form "is the window on a screen" reports as a skip: use it only
// where those checks do not matter.
//
// In both modes the process never takes focus: the app is kept an accessory app, activation requests are dropped,
// and makeKeyAndOrderFront: only orders the window in.
//
// Set GM_PULP_TEST_WINDOWS_LOG=<file> to append one line per window that is placed.
//
// Include this header in an Objective-C++ translation unit of a test or probe and it installs itself before main().
// Only GM_PULP_TEST_WINDOWS_ONSCREEN=1 or GM_PULP_TEST_WINDOWS_OFFSCREEN=0 leaves nothing swizzled.
#pragma once

#import <AppKit/AppKit.h>
#import <objc/runtime.h>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <unistd.h>

namespace gm_test_window
{
	// The placement in force: Off (windows are shown where the test puts them), Invisible or Beyond. With nothing set it is Beyond.
	enum class Mode { Off, Invisible, Beyond };

	inline Mode mode()
	{
		const char* on = std::getenv("GM_PULP_TEST_WINDOWS_ONSCREEN");
		if (on != nullptr && *on != '\0' && std::strcmp(on, "0") != 0)
			return Mode::Off;
		const char* v = std::getenv("GM_PULP_TEST_WINDOWS_OFFSCREEN");
		if (v == nullptr)
			return Mode::Beyond;
		if (*v == '\0' || std::strcmp(v, "0") == 0)
			return Mode::Off;
		return std::strcmp(v, "beyond") == 0 ? Mode::Beyond : Mode::Invisible;
	}

	inline bool enabled() { return mode() != Mode::Off; }

	inline bool beyond_mode() { return mode() == Mode::Beyond; }

	inline bool invisible_mode() { return mode() == Mode::Invisible; }

	// Appends one line per window that is placed (what was asked for, what is used) to GM_PULP_TEST_WINDOWS_LOG
	inline void log_placement(NSWindow* w, NSRect from, NSRect to)
	{
		const char* path = std::getenv("GM_PULP_TEST_WINDOWS_LOG");
		if (!path || !*path)
			return;
		if (FILE* f = std::fopen(path, "a"))
		{
			std::fprintf(f, "pid=%d window=%ld asked=%.0f,%.0f,%.0fx%.0f used=%.0f,%.0f mode=%s\n", getpid(), static_cast<long>(w.windowNumber),
				from.origin.x, from.origin.y, from.size.width, from.size.height, to.origin.x, to.origin.y, invisible_mode() ? "invisible" : "beyond");
			std::fclose(f);
		}
	}

	// The union of every screen, in global coordinates
	inline NSRect screens_union()
	{
		NSRect u = NSZeroRect;
		BOOL first = YES;
		for (NSScreen* s in NSScreen.screens)
		{
			u = first ? s.frame : NSUnionRect(u, s.frame);
			first = NO;
		}
		return u;
	}

	inline bool on_a_display(NSRect f)
	{
		for (NSScreen* s in NSScreen.screens)
			if (NSIntersectsRect(f, s.frame))
				return true;
		return false;
	}

	// A frame that touches no display: x moved to the right of the union, y and size unchanged
	inline NSRect offscreen(NSRect f)
	{
		if (invisible_mode() || !on_a_display(f))
			return f;
		const NSRect u = screens_union();
		f.origin.x = f.origin.x - NSMinX(u) + NSMaxX(u) + 1000.0;
		return f;
	}

	inline IMP g_set_frame_display = nullptr;
	inline IMP g_set_frame_display_animate = nullptr;
	inline IMP g_set_frame_origin = nullptr;
	inline IMP g_set_top_left = nullptr;
	inline IMP g_center = nullptr;
	inline IMP g_constrain = nullptr;
	inline IMP g_order_window = nullptr;
	inline IMP g_order_front = nullptr;
	inline IMP g_order_front_regardless = nullptr;
	inline IMP g_make_key_and_order_front = nullptr;
	inline IMP g_set_is_visible = nullptr;

	inline IMP g_set_alpha = nullptr;
	inline IMP g_activate_ignoring = nullptr;
	inline IMP g_activate = nullptr;
	inline IMP g_set_policy = nullptr;

	inline void move_off(NSWindow* w)
	{
		const NSRect f = w.frame;
		if (invisible_mode())
		{
			// in place, transparent, click-through (events a test sends to the window itself are unaffected)
			((void (*)(id, SEL, CGFloat))g_set_alpha)(w, @selector(setAlphaValue:), 0.0);
			w.ignoresMouseEvents = YES;
			log_placement(w, f, f);
			return;
		}
		const NSRect g = offscreen(f);
		if (!NSEqualRects(f, g))
			((void (*)(id, SEL, NSRect, BOOL))g_set_frame_display)(w, @selector(setFrame:display:), g, NO);
		log_placement(w, f, g);
	}

	inline IMP swap(SEL sel, id block)
	{
		Method m = class_getInstanceMethod([NSWindow class], sel);
		IMP original = method_getImplementation(m);
		method_setImplementation(m, imp_implementationWithBlock(block));
		return original;
	}

	inline void install()
	{
		static bool done = false;
		if (done || !enabled())
			return;
		done = true;
		g_set_alpha = swap(@selector(setAlphaValue:), ^void(NSWindow* w, CGFloat a) {
			((void (*)(id, SEL, CGFloat))g_set_alpha)(w, @selector(setAlphaValue:), invisible_mode() && w.isVisible ? 0.0 : a);
		});
		g_set_frame_display = swap(@selector(setFrame:display:), ^void(NSWindow* w, NSRect f, BOOL d) {
			((void (*)(id, SEL, NSRect, BOOL))g_set_frame_display)(w, @selector(setFrame:display:), offscreen(f), d);
		});
		g_set_frame_display_animate = swap(@selector(setFrame:display:animate:), ^void(NSWindow* w, NSRect f, BOOL d, BOOL a) {
			((void (*)(id, SEL, NSRect, BOOL, BOOL))g_set_frame_display_animate)(w, @selector(setFrame:display:animate:), offscreen(f), d, NO);
		});
		g_set_frame_origin = swap(@selector(setFrameOrigin:), ^void(NSWindow* w, NSPoint p) {
			NSRect f = w.frame;
			f.origin = p;
			((void (*)(id, SEL, NSPoint))g_set_frame_origin)(w, @selector(setFrameOrigin:), offscreen(f).origin);
		});
		g_set_top_left = swap(@selector(setFrameTopLeftPoint:), ^void(NSWindow* w, NSPoint p) {
			NSRect f = w.frame;
			f.origin = NSMakePoint(p.x, p.y - f.size.height);
			const NSRect g = offscreen(f);
			((void (*)(id, SEL, NSPoint))g_set_top_left)(w, @selector(setFrameTopLeftPoint:), NSMakePoint(g.origin.x, g.origin.y + g.size.height));
		});
		g_center = swap(@selector(center), ^void(NSWindow* w) {
			((void (*)(id, SEL))g_center)(w, @selector(center));
			move_off(w);
		});
		g_constrain = swap(@selector(constrainFrameRect:toScreen:), ^NSRect(NSWindow*, NSRect f, NSScreen*) { return f; });
		g_order_window = swap(@selector(orderWindow:relativeTo:), ^void(NSWindow* w, NSWindowOrderingMode mode, NSInteger other) {
			if (mode != NSWindowOut)
				move_off(w);
			((void (*)(id, SEL, NSWindowOrderingMode, NSInteger))g_order_window)(w, @selector(orderWindow:relativeTo:), mode, other);
		});
		g_order_front = swap(@selector(orderFront:), ^void(NSWindow* w, id sender) {
			move_off(w);
			((void (*)(id, SEL, id))g_order_front)(w, @selector(orderFront:), sender);
		});
		g_order_front_regardless = swap(@selector(orderFrontRegardless), ^void(NSWindow* w) {
			move_off(w);
			((void (*)(id, SEL))g_order_front_regardless)(w, @selector(orderFrontRegardless));
		});
		g_make_key_and_order_front = swap(@selector(makeKeyAndOrderFront:), ^void(NSWindow* w, id sender) {
			move_off(w);
			// ordered in, never made key: key status would take focus from whoever is typing
			((void (*)(id, SEL, id))g_order_front)(w, @selector(orderFront:), sender);
		});
		auto swap_app = [](SEL sel, id block) {
			Method m = class_getInstanceMethod([NSApplication class], sel);
			IMP original = method_getImplementation(m);
			method_setImplementation(m, imp_implementationWithBlock(block));
			return original;
		};
		g_activate_ignoring = swap_app(@selector(activateIgnoringOtherApps:), ^void(NSApplication*, BOOL) {});
		if ([NSApplication instancesRespondToSelector:@selector(activate)])
			g_activate = swap_app(@selector(activate), ^void(NSApplication*) {});
		g_set_policy = swap_app(@selector(setActivationPolicy:), ^BOOL(NSApplication* a, NSApplicationActivationPolicy p) {
			return ((BOOL (*)(id, SEL, NSApplicationActivationPolicy))g_set_policy)(a, @selector(setActivationPolicy:),
				p == NSApplicationActivationPolicyRegular ? NSApplicationActivationPolicyAccessory : p);
		});
		g_set_is_visible = swap(@selector(setIsVisible:), ^void(NSWindow* w, BOOL v) {
			if (v)
				move_off(w);
			((void (*)(id, SEL, BOOL))g_set_is_visible)(w, @selector(setIsVisible:), v);
		});
	}

	namespace detail
	{
		__attribute__((constructor)) inline void install_before_main() { install(); }
	}
}
