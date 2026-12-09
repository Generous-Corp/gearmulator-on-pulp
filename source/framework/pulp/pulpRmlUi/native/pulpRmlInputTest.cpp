// Table tests for the input translation (pulpRmlInput.h): each rule upstream applies
// to the original framework's events, applied to the native surface's.

#include "pulpRmlInput.h"

#include <cstdio>
#include <string>

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}
}

int main()
{
	using namespace pulp::native;
	using namespace juceRmlUi::pulpInput;
	using KI = Rml::Input::KeyIdentifier;

	// wheel
	{
		WheelEvent detentUp;
		detentUp.dy = 1.0;	// one detent away from the user: content moves down
		check(toRmlWheel(detentUp).y == -1.0f, "wheel: one detent up is -1 RmlUi unit");
		check(toRmlWheel(detentUp).y != 1.0f, "wheel control: the sign is not inverted a second time");

		WheelEvent pad;
		pad.precise = true;
		pad.dy = -80.0;
		check(toRmlWheel(pad).y == 1.0f, "wheel: 80 trackpad points down is +1 unit (80 dp)");

		WheelEvent fling;
		fling.dy = -50.0;
		check(toRmlWheel(fling).y == 10.0f, "wheel: at most 10 units per event");

		WheelEvent horizontal;
		horizontal.dx = 2.0;
		check(toRmlWheel(horizontal).x == -2.0f && toRmlWheel(horizontal).y == 0.0f, "wheel: x is translated on its own");
	}

	// modifiers and buttons
	{
		check(toRmlModifiers(modifier_shift) == Rml::Input::KM_SHIFT, "modifiers: shift");
		check(toRmlModifiers(modifier_control) == Rml::Input::KM_CTRL, "modifiers: control");
		check(toRmlModifiers(modifier_option) == Rml::Input::KM_ALT, "modifiers: option is alt");
		check(toRmlModifiers(modifier_command) == Rml::Input::KM_META, "modifiers: command is meta, as upstream");
		check(toRmlModifiers(modifier_caps_lock) == 0, "modifiers: caps lock is not passed, as upstream");

		PointerEvent e;
		e.button = PointerButton::left;
		e.button_number = 0;
		check(toRmlMouseButton(e) == 0, "button: left is 0");
		e.button = PointerButton::right;
		e.button_number = 1;
		check(toRmlMouseButton(e) == 1, "button: right is 1");
		e.button = PointerButton::middle;
		e.button_number = 2;
		check(toRmlMouseButton(e) == 2, "button: middle is 2");
		e.button = PointerButton::other;
		e.button_number = 4;
		check(toRmlMouseButton(e) == 0, "button: further buttons count as left, as upstream");
		PointerEvent ctrlClick;
		ctrlClick.button = PointerButton::left;
		ctrlClick.button_number = 0;
		ctrlClick.modifiers = modifier_control;
		check(toRmlMouseButton(ctrlClick) == 0, "button: control-click stays a left click (the element decides it is a context click)");
	}

	// keys whose character follows as text (Win32)
	{
		KeyEvent letter;
		letter.kind = KeyKind::down;
		letter.key = Key::p;
		check(characterFollowsKey(letter), "text follows: a letter key-down with no characters");
		KeyEvent withChars = letter;
		withChars.characters = "p";
		check(!characterFollowsKey(withChars), "text follows control: a key that carries its characters types them itself");
		KeyEvent up = letter;
		up.kind = KeyKind::up;
		check(!characterFollowsKey(up), "text follows control: a key-up has no text");
		KeyEvent chord = letter;
		chord.modifiers = modifier_control;
		check(!characterFollowsKey(chord), "text follows control: a Control chord is a shortcut");
		chord.modifiers = modifier_command;
		check(!characterFollowsKey(chord), "text follows control: a Command chord is a shortcut");
		for (const auto k : {Key::backspace, Key::delete_forward, Key::left, Key::right, Key::up, Key::down, Key::home, Key::end, Key::enter, Key::tab, Key::escape, Key::keypad_enter, Key::f5, Key::shift_left})
		{
			KeyEvent e;
			e.kind = KeyKind::down;
			e.key = k;
			check(!characterFollowsKey(e), std::string("text follows control: ") + std::string(key_name(k)) + " edits or navigates and is not text");
		}
		for (const auto k : {Key::a, Key::z, Key::digit_0, Key::digit_9, Key::space, Key::minus, Key::slash, Key::period, Key::keypad_5, Key::keypad_plus})
		{
			KeyEvent e;
			e.kind = KeyKind::down;
			e.key = k;
			check(characterFollowsKey(e), std::string("text follows: ") + std::string(key_name(k)) + " is printable");
		}
	}

	// keys
	{
		check(toRmlKey(Key::a) == KI::KI_A && toRmlKey(Key::z) == KI::KI_Z, "keys: letters");
		check(toRmlKey(Key::digit_5) == KI::KI_5, "keys: digits");
		check(toRmlKey(Key::f5) == KI::KI_F5 && toRmlKey(Key::f24) == KI::KI_F24, "keys: function keys up to F24");
		check(toRmlKey(Key::keypad_7) == KI::KI_NUMPAD7, "keys: keypad digits are their own keys");
		check(toRmlKey(Key::keypad_enter) == KI::KI_RETURN, "keys: keypad Enter is Return");
		check(toRmlKey(Key::help) == KI::KI_INSERT, "keys: Help is Insert, as JUCE maps it on macOS");
		check(toRmlKey(Key::page_up) == KI::KI_PRIOR && toRmlKey(Key::page_down) == KI::KI_NEXT, "keys: page up and down");
		check(toRmlKey(Key::semicolon) == KI::KI_OEM_1 && toRmlKey(Key::minus) == KI::KI_OEM_MINUS, "keys: the punctuation upstream maps");
		check(toRmlKey(Key::comma) == KI::KI_UNKNOWN, "keys control: punctuation upstream leaves out stays unknown");
	}

	// typed text
	{
		KeyEvent a;
		a.key = Key::a;
		a.characters = "a";
		check(textForKey(a, false) == "a", "text: a printable key types its character");

		KeyEvent ret;
		ret.key = Key::enter;
		ret.characters = "\r";
		check(textForKey(ret, true) == "\n", "text: Return types a line break into a textarea");
		check(textForKey(ret, false).empty(), "text control: Return types nothing elsewhere");

		KeyEvent cmdA = a;
		cmdA.modifiers = modifier_command;
		check(textForKey(cmdA, false).empty(), "text: a command chord types nothing");

		KeyEvent f5;
		f5.key = Key::f5;
		f5.characters = "\xef\x9c\x88";	// U+F708, AppKit's F5 character
		check(textForKey(f5, false).empty(), "text: function keys type nothing");

		KeyEvent up = a;
		up.kind = KeyKind::up;
		check(textForKey(up, false).empty(), "text: a key release types nothing");
	}

	std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
