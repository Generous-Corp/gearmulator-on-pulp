#pragma once

// Translation from Pulp native-surface input to RmlUi, as upstream translates the original framework's
// (juceRmlComponent.cpp and rmlHelperJuce.cpp). Pure functions, so tests can check
// each rule on its own.

#include <pulp/native/input.hpp>

#include "RmlUi/Core/Input.h"
#include "RmlUi/Core/Types.h"

namespace juceRmlUi::pulpInput
{
	// RmlUi modifier flags. Command is meta, as upstream maps the original framework's command key.
	int toRmlModifiers(uint32_t _modifiers);

	// 0 left, 1 right, 2 middle. Upstream checks right, then middle, else left.
	int toRmlMouseButton(const pulp::native::PointerEvent& _event);

	// The key upstream maps the same physical key to; KI_UNKNOWN for keys it leaves out.
	Rml::Input::KeyIdentifier toRmlKey(pulp::native::Key _key);

	// Wheel deltas in RmlUi units (notches; 80 dp each for precise scrolling), sign as
	// RmlUi wants it (positive scrolls right and down), at most 10 per event.
	Rml::Vector2f toRmlWheel(const pulp::native::WheelEvent& _event);

	// The text a key press types into RmlUi, as upstream takes the original framework's text character:
	// one printable character, or a line break for Return into a textarea.
	std::string textForKey(const pulp::native::KeyEvent& _event, bool _focusIsTextArea);

	// Whether the surface will send the character of this key-down as text input: a platform that reports a key's
	// characters apart from the key (Win32: WM_CHAR follows WM_KEYDOWN) leaves KeyEvent::characters empty, so
	// textForKey types nothing, and the character arrives as text only if the key is declined. True for a printable key
	// with no characters and no Control or Command held; a key that edits or navigates (Backspace, arrows, Enter) is
	// false, as is any key-up.
	bool characterFollowsKey(const pulp::native::KeyEvent& _event);
}
