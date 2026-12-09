// The screen arithmetic of editorScreen.h (every platform) and, with --provider, the real platform provider.
// --provider reads the screen it is given: the expected work area comes in GM_SCREEN_EXPECT as "WxH" (a run under
// Xvfb names the fake screen it started), and with no display it skips (exit 77).

#include "editorScreen.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace jucePluginEditorLib::screen;

namespace
{
	int g_failed = 0;

	void check(const bool _ok, const char* _what)
	{
		std::printf("%s  %s\n", _ok ? "ok  " : "FAIL", _what);
		if (!_ok)
			++g_failed;
	}

	bool eq(const Area& _a, const int _w, const int _h) { return _a.width == _w && _a.height == _h; }

	void pure()
	{
		// _NET_WORKAREA: two desktops, the second one smaller
		const long wa[] = {0, 0, 1920, 1040, 0, 30, 1920, 1010};
		Rect r;
		check(netWorkAreaRect(wa, 8, 0, r) && r.w == 1920 && r.h == 1040, "work area, desktop 0");
		check(netWorkAreaRect(wa, 8, 1, r) && r.y == 30 && r.h == 1010, "work area, desktop 1");
		check(netWorkAreaRect(wa, 8, 7, r) && r.h == 1040, "desktop out of range uses the first");
		check(netWorkAreaRect(wa, 8, -1, r) && r.h == 1040, "negative desktop uses the first");
		check(!netWorkAreaRect(wa, 3, 0, r), "fewer than four values is no work area");
		check(!netWorkAreaRect(nullptr, 8, 0, r), "no data is no work area");
		const long zero[] = {0, 0, 0, 0};
		check(!netWorkAreaRect(zero, 4, 0, r), "an empty work area is none");

		// control: the same call must answer false for the broken input above and true for the good one, so a
		// function that always answers true or always false cannot pass
		check(netWorkAreaRect(wa, 4, 0, r), "control: one desktop's four values are enough");

		const Rect a{0, 0, 100, 100}, b{50, 50, 100, 100}, c{200, 0, 10, 10};
		const Rect ab = intersect(a, b);
		check(ab.x == 50 && ab.y == 50 && ab.w == 50 && ab.h == 50, "intersect overlaps");
		const Rect ac = intersect(a, c);
		check(ac.w == 0 && ac.h == 0, "intersect of disjoint rectangles is empty");
		const Rect touch = intersect(a, Rect{100, 0, 10, 10});
		check(touch.w == 0, "rectangles that only touch do not overlap");

		const Rect mons[] = {{0, 0, 1920, 1080}, {1920, 0, 2560, 1440}};
		check(pickMonitor(mons, 2, 100, 100) == 0, "point on the first monitor");
		check(pickMonitor(mons, 2, 2000, 100) == 1, "point on the second monitor");
		check(pickMonitor(mons, 2, 9000, 9000) == 0, "point on none falls back to the first");
		check(pickMonitor(mons, 0, 0, 0) == -1 && pickMonitor(nullptr, 2, 0, 0) == -1, "no monitors");

		// a panel on the first monitor's top (_NET_WORKAREA is the union's bounding strip, here the first monitor's)
		const Rect work{0, 28, 4480, 1412};
		check(eq(workAreaOnMonitor(mons, 2, 100, 100, &work), 1920, 1052), "work area limits the first monitor");
		check(eq(workAreaOnMonitor(mons, 2, 2000, 100, &work), 2560, 1412), "second monitor is not shrunk to the first's size");
		check(eq(workAreaOnMonitor(mons, 2, 100, 100, nullptr), 1920, 1080), "no work area: the monitor");
		const Rect off{5000, 5000, 100, 100};
		check(eq(workAreaOnMonitor(mons, 2, 100, 100, &off), 1920, 1080), "a work area off the monitor is ignored");
		check(eq(workAreaOnMonitor(nullptr, 0, 0, 0, &work), 4480, 1412), "no monitors: the work area alone");
		check(eq(workAreaOnMonitor(nullptr, 0, 0, 0, nullptr), 0, 0), "nothing known: {0, 0}");

		check(eq(toPoints(1920, 1040, 96), 1920, 1040), "96 dpi is one to one");
		check(eq(toPoints(3840, 2080, 192), 1920, 1040), "192 dpi halves");
		check(eq(toPoints(2400, 1300, 144), 1600, 866), "144 dpi (150 %) floors");
		check(eq(toPoints(1000, 700, 0), 1000, 700), "unknown dpi leaves the size");
	}

	int provider()
	{
#ifdef GM_SCREEN_TEST_NO_PROVIDER
		std::puts("skip  macOS answers through NSScreen (EditorWindowPulp::visibleScreenSize), not this provider");
		return 77;
#else
		const char* expect = std::getenv("GM_SCREEN_EXPECT");
#if !defined(_WIN32)
		const char* display = std::getenv("DISPLAY");
		if (!display || !*display)
		{
			std::puts("skip  no DISPLAY");
			return 77;
		}
#endif
		const Area a = platformWorkArea(nullptr);
		std::printf("provider: %d x %d\n", a.width, a.height);
		int w = 0, h = 0;
		if (!expect || std::sscanf(expect, "%dx%d", &w, &h) != 2)
		{
			std::puts("FAIL  GM_SCREEN_EXPECT=WxH is not set");
			return 1;
		}
		check(eq(a, w, h), "provider names the screen's work area");
		// control: a wrong expectation must not pass the same comparison
		check(!eq(a, w + 1, h), "control: a one pixel wider expectation differs");
		return g_failed ? 1 : 0;
#endif
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc > 1 && !std::strcmp(_argv[1], "--provider"))
		return provider();
	pure();
	std::printf("%s\n", g_failed ? "FAILED" : "all rows passed");
	return g_failed ? 1 : 0;
}
