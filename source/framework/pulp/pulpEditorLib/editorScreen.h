#pragma once

// The usable area of the screen an editor window opens on, for EditorWindowPulp::fitToScreen. The arithmetic (work
// area properties, monitor choice, DPI) is pure and tested on every platform; each platform's provider only asks the
// system for the numbers (editorScreenX11.cpp, editorScreenWin.cpp; macOS answers in editorWindowScreenPulp.mm).

#include <cstddef>

namespace jucePluginEditorLib::screen
{
	struct Area
	{
		int width = 0;
		int height = 0;
	};

	struct Rect
	{
		int x = 0;
		int y = 0;
		int w = 0;
		int h = 0;
	};

	// One desktop's rectangle from an X11 _NET_WORKAREA property (x, y, width, height per desktop, as longs). A
	// desktop outside the list falls back to the first one; no usable entry or a non-positive size gives false
	bool netWorkAreaRect(const long* _data, size_t _count, long _desktop, Rect& _out);

	// the overlap of two rectangles (w and h are 0 when they do not overlap)
	Rect intersect(const Rect& _a, const Rect& _b);

	// the index of the monitor holding the point, else 0 (the first monitor); -1 for none
	int pickMonitor(const Rect* _monitors, size_t _count, int _px, int _py);

	// the work area of the monitor the point is on: the monitor's rectangle limited by the desktop's work area (a
	// window manager's panels), or the monitor alone where there is no work area. No monitors: the work area alone
	Area workAreaOnMonitor(const Rect* _monitors, size_t _count, int _px, int _py, const Rect* _workArea);

	// physical pixels to logical points at a DPI (96 is one to one); a DPI of 0 or less leaves the size as it is
	Area toPoints(int _widthPx, int _heightPx, int _dpi);

	// The platform's answer for the window that hosts the editor (an X11 Window or an HWND, null: the primary
	// monitor), in logical points. {0, 0} when it cannot be told (no display, no query): nothing is fitted then.
	// Apple builds do not use this; their answer is EditorWindowPulp::visibleScreenSize
	Area platformWorkArea(void* _nativeWindow);
}
