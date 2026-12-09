// The OpenGL 3 window backend on Windows: it reports a surface, installs the client's input handler, keyboard
// focus and cursor on Pulp's Win32 GlSurface, and a scripted pointer press, drag and release, key and text reach the
// handler. The window messages are sent to the surface's child window, as the system delivers them. No GL context is
// needed: the window procedure runs whether or not a context can be made. Windows only; elsewhere the test passes
// with a note.

#include <cstdio>
#include <string>

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>

#include "pulpGl3Backend.h"

#include <pulp/native/input.hpp>

#include <vector>

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	LRESULT CALLBACK hostProc(HWND _h, UINT _m, WPARAM _w, LPARAM _l) { return DefWindowProcA(_h, _m, _w, _l); }

	HWND makeHost()
	{
		WNDCLASSA wc{};
		wc.lpfnWndProc = hostProc;
		wc.hInstance = GetModuleHandleA(nullptr);
		wc.lpszClassName = "gmGl3WindowInputTestHost";
		wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
		RegisterClassA(&wc);
		return CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, "host", WS_POPUP | WS_CLIPCHILDREN, -32000, -32000, 400, 300, nullptr, nullptr, wc.hInstance, nullptr);
	}

	struct Seen
	{
		std::vector<pulp::native::PointerEvent> pointer;
		std::vector<pulp::native::KeyEvent> key;
		std::vector<std::string> text;
		std::vector<bool> focus;
		bool takeKeys = false;	// the client's answer to a key
	};
}

int main()
{
	using namespace pulp::native;

	HWND host = makeHost();
	check(host != nullptr, "setup: a host window exists");

	auto backend = juceRmlUi::createGl3WindowBackend({});
	check(backend != nullptr, "setup: the window backend is created");
	if (!backend || !host)
		return 1;

	check(backend->hasSurface(), "the backend reports a surface where the SDK delivers input");

	Seen seen;
	InputHandler handler;
	handler.pointer = [&seen](const PointerEvent& _e) { seen.pointer.push_back(_e); };
	handler.key = [&seen](const KeyEvent& _e) { seen.key.push_back(_e); return seen.takeKeys; };
	handler.text = [&seen](const std::string& _t) { seen.text.push_back(_t); };
	handler.focus = [&seen](const FocusEvent& _e) { seen.focus.push_back(_e.focused); };
	backend->setInputHandler(std::move(handler));
	backend->setCursor(Cursor::pointing_hand);
	check(backend->attachTo(host), "the backend attaches to the host window");

	HWND view = static_cast<HWND>(backend->nativeView());
	check(view != nullptr && IsWindow(view) && GetParent(view) == host, "the view is a child window of the host's");
	if (!view)
		return 1;

	// a press, a drag with the button held, and the release
	const LPARAM at = MAKELPARAM(40, 50);
	SendMessageA(view, WM_MOUSEMOVE, 0, at);
	SendMessageA(view, WM_LBUTTONDOWN, MK_LBUTTON, at);
	for (int i = 1; i <= 5; ++i)
		SendMessageA(view, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(40, 50 - i * 10));
	SendMessageA(view, WM_LBUTTONUP, 0, MAKELPARAM(40, 0));

	int downs = 0, ups = 0, drags = 0;
	double lastDragY = 1e9;
	bool dragsHoldLeft = true;
	for (const auto& e : seen.pointer)
	{
		if (e.kind == PointerKind::down && e.button == PointerButton::left && e.x == 40 && e.y == 50)
			++downs;
		if (e.kind == PointerKind::up && e.button == PointerButton::left)
			++ups;
		if (e.kind == PointerKind::drag)
		{
			++drags;
			dragsHoldLeft = dragsHoldLeft && (e.buttons_held & 1u);
			lastDragY = e.y;
		}
	}
	check(downs == 1, "a left press reaches the handler once, at its position");
	check(drags == 5 && dragsHoldLeft, "five drag moves reach the handler with the left button held");
	check(lastDragY == 0, "the last drag position is where the pointer went");
	check(ups == 1, "the release reaches the handler");

	// the cursor
	SendMessageA(view, WM_SETCURSOR, reinterpret_cast<WPARAM>(view), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
	check(GetCursor() == LoadCursorA(nullptr, IDC_HAND), "the pointing-hand cursor the client asked for is the one shown over the view");

	// keyboard focus: with none, the surface does not take the keyboard; with text it does
	check(backend->keyboardFocus() == KeyboardFocus::none, "keyboard focus starts as none");
	backend->setKeyboardFocus(KeyboardFocus::text);
	check(backend->keyboardFocus() == KeyboardFocus::text, "the backend keeps the text keyboard focus it was given");
	check(GetFocus() == view, "with text focus the view holds the keyboard");

	// a key the client declines becomes text; a character reaches the text handler
	seen.takeKeys = false;
	SendMessageA(view, WM_KEYDOWN, 'P', (MapVirtualKeyA('P', 0) << 16) | 1);
	SendMessageA(view, WM_CHAR, 'p', (MapVirtualKeyA('P', 0) << 16) | 1);
	SendMessageA(view, WM_KEYUP, 'P', (MapVirtualKeyA('P', 0) << 16) | 1 | 0xC0000000);
	check(!seen.key.empty() && seen.key.front().kind == KeyKind::down, "a key-down reaches the key handler while the view holds text focus");
	check(seen.text.size() == 1 && seen.text.front() == "p", "the character of a declined key reaches the text handler");

	// a key the client takes does not also become text
	seen.takeKeys = true;
	seen.text.clear();
	SendMessageA(view, WM_KEYDOWN, 'Q', (MapVirtualKeyA('Q', 0) << 16) | 1);
	SendMessageA(view, WM_CHAR, 'q', (MapVirtualKeyA('Q', 0) << 16) | 1);
	SendMessageA(view, WM_KEYUP, 'Q', (MapVirtualKeyA('Q', 0) << 16) | 1 | 0xC0000000);
	check(seen.text.empty(), "a character of a key the client took is not delivered as text");

	// with no keyboard focus the keys are the host's: the handler is not offered them
	backend->setKeyboardFocus(KeyboardFocus::none);
	const size_t keysBefore = seen.key.size();
	SendMessageA(view, WM_KEYDOWN, 'W', (MapVirtualKeyA('W', 0) << 16) | 1);
	SendMessageA(view, WM_KEYUP, 'W', (MapVirtualKeyA('W', 0) << 16) | 1 | 0xC0000000);
	check(seen.key.size() == keysBefore, "with no keyboard focus a key is not offered to the client");

	check(!seen.focus.empty(), "the handler was told about focus when the view took the keyboard");

	backend->detach();
	DestroyWindow(host);
	std::printf("%s\n", g_failures ? "FAILED" : "ALL PASSED");
	return g_failures ? 1 : 0;
}

#else

int main()
{
	std::printf("skipped: the Win32 window backend is Windows only\n");
	return 0;
}

#endif
