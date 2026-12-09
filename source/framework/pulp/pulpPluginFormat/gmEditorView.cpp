#include "gmEditorView.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace pulpPluginLib
{
#if defined(_WIN32)
	// The surface's child window (an HWND) takes the size in pixels; the host's window is the host's to size.
	bool gmSetNativeViewSize(void* _view, int _width, int _height)
	{
		if (!_view)
			return false;
		const auto hwnd = static_cast<HWND>(_view);
		RECT client{};
		if (GetClientRect(hwnd, &client) && client.right == _width && client.bottom == _height)
			return true;
		return SetWindowPos(hwnd, nullptr, 0, 0, _width, _height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE) != FALSE;
	}
#else
	// The X11 surface's child window fills the host's window and follows its size on its own (dispatchEvents), so there is
	// no view to resize; the editor only needs to know that one exists.
	bool gmSetNativeViewSize(void* _view, int, int)
	{
		return _view != nullptr;
	}
#endif
}
