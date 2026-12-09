// The Windows provider: the work area (the monitor without the taskbar) of the monitor the editor's window is on, or
// of the primary monitor when there is no window yet, in logical points (the monitor's DPI over 96). The DPI calls
// are looked up at run time because they are not on every supported Windows.

#include "editorScreen.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace jucePluginEditorLib::screen
{
	namespace
	{
		int monitorDpi(HMONITOR _monitor)
		{
			int dpi = 96;
			if (HMODULE shcore = LoadLibraryW(L"shcore.dll"))
			{
				using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
				if (const auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor")))
				{
					UINT x = 0, y = 0;
					if (SUCCEEDED(fn(_monitor, 0 /* MDT_EFFECTIVE_DPI */, &x, &y)) && x > 0)
						dpi = static_cast<int>(x);
				}
				FreeLibrary(shcore);
			}
			return dpi;
		}
	}

	Area platformWorkArea(void* _nativeWindow)
	{
		HMONITOR monitor = _nativeWindow
			? MonitorFromWindow(static_cast<HWND>(_nativeWindow), MONITOR_DEFAULTTOPRIMARY)
			: MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
		if (!monitor)
			return {};
		MONITORINFO info{};
		info.cbSize = sizeof(info);
		if (!GetMonitorInfoW(monitor, &info))
			return {};
		const RECT& r = info.rcWork;
		return toPoints(static_cast<int>(r.right - r.left), static_cast<int>(r.bottom - r.top), monitorDpi(monitor));
	}
}

#endif
