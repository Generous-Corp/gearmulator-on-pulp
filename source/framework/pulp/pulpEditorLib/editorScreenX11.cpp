// The X11 provider: the work area (_NET_WORKAREA, set by the window manager's panels) of the monitor the editor's
// window is on, through libX11 and, for the monitors, libXinerama, both loaded at run time so a build needs no X11
// headers or libraries and a machine without a display answers {0, 0}. Only the few declarations used are repeated
// here; they are X11's stable ABI.

#include "editorScreen.h"

#if defined(__linux__)

#include <dlfcn.h>

#include <cstdlib>
#include <vector>

namespace jucePluginEditorLib::screen
{
	namespace
	{
		using XDisplay = void;
		using XWindow = unsigned long;
		using XAtom = unsigned long;

		struct XineramaScreenInfo
		{
			int screen_number;
			short x_org, y_org, width, height;
		};

		struct Lib
		{
			void* h = nullptr;
			~Lib()
			{
				if (h)
					dlclose(h);
			}
			template<typename F> F sym(const char* _n) const { return h ? reinterpret_cast<F>(dlsym(h, _n)) : nullptr; }
		};

		constexpr XAtom CardinalAtom = 6;	// XA_CARDINAL
	}

	Area platformWorkArea(void* _nativeWindow)
	{
		Lib x11;
		x11.h = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
		if (!x11.h)
			return {};

		const auto openDisplay = x11.sym<XDisplay* (*)(const char*)>("XOpenDisplay");
		const auto closeDisplay = x11.sym<int (*)(XDisplay*)>("XCloseDisplay");
		const auto defaultScreen = x11.sym<int (*)(XDisplay*)>("XDefaultScreen");
		const auto rootWindow = x11.sym<XWindow (*)(XDisplay*, int)>("XRootWindow");
		const auto internAtom = x11.sym<XAtom (*)(XDisplay*, const char*, int)>("XInternAtom");
		const auto getProperty = x11.sym<int (*)(XDisplay*, XWindow, XAtom, long, long, int, XAtom, XAtom*, int*, unsigned long*, unsigned long*, unsigned char**)>("XGetWindowProperty");
		const auto freeData = x11.sym<int (*)(void*)>("XFree");
		const auto displayWidth = x11.sym<int (*)(XDisplay*, int)>("XDisplayWidth");
		const auto displayHeight = x11.sym<int (*)(XDisplay*, int)>("XDisplayHeight");
		const auto translate = x11.sym<int (*)(XDisplay*, XWindow, XWindow, int, int, int*, int*, XWindow*)>("XTranslateCoordinates");
		if (!openDisplay || !closeDisplay || !defaultScreen || !rootWindow || !internAtom || !getProperty || !freeData || !displayWidth || !displayHeight)
			return {};

		XDisplay* dpy = openDisplay(nullptr);
		if (!dpy)
			return {};
		const int scr = defaultScreen(dpy);
		const XWindow root = rootWindow(dpy, scr);

		auto cardinals = [&](const char* _name) {
			std::vector<long> out;
			XAtom type = 0;
			int format = 0;
			unsigned long n = 0, after = 0;
			unsigned char* data = nullptr;
			// an atom nobody has created (no window manager) is 0, and asking for it is a protocol error that the
			// default handler turns into an exit of the host: skip it
			const XAtom atom = internAtom(dpy, _name, 1);
			if (atom && getProperty(dpy, root, atom, 0, 4096, 0, CardinalAtom, &type, &format, &n, &after, &data) == 0 && data)
			{
				if (type == CardinalAtom && format == 32)
					out.assign(reinterpret_cast<long*>(data), reinterpret_cast<long*>(data) + n);	// format 32 is long-sized
				freeData(data);
			}
			return out;
		};

		const auto desktop = cardinals("_NET_CURRENT_DESKTOP");
		const auto workAreas = cardinals("_NET_WORKAREA");
		Rect work;
		const bool hasWork = netWorkAreaRect(workAreas.data(), workAreas.size(), desktop.empty() ? 0 : desktop[0], work);

		// where the editor's window is, for the choice of monitor; without one, the first monitor
		int px = 0, py = 0;
		if (_nativeWindow && translate)
		{
			XWindow child;
			if (!translate(dpy, reinterpret_cast<XWindow>(_nativeWindow), root, 0, 0, &px, &py, &child))
				px = py = 0;
		}

		std::vector<Rect> monitors;
		Lib xin;
		xin.h = dlopen("libXinerama.so.1", RTLD_NOW | RTLD_LOCAL);
		if (xin.h)
		{
			const auto active = xin.sym<int (*)(XDisplay*)>("XineramaIsActive");
			const auto query = xin.sym<XineramaScreenInfo* (*)(XDisplay*, int*)>("XineramaQueryScreens");
			if (active && query && active(dpy))
			{
				int n = 0;
				if (XineramaScreenInfo* info = query(dpy, &n))
				{
					for (int i = 0; i < n; ++i)
						monitors.push_back({info[i].x_org, info[i].y_org, info[i].width, info[i].height});
					freeData(info);
				}
			}
		}
		if (monitors.empty())
			monitors.push_back({0, 0, displayWidth(dpy, scr), displayHeight(dpy, scr)});

		const Area a = workAreaOnMonitor(monitors.data(), monitors.size(), px, py, hasWork ? &work : nullptr);
		closeDisplay(dpy);
		return a;
	}
}

#endif
