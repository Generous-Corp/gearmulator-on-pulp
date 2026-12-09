#include "pulpRmlInput.h"

#include <algorithm>

namespace juceRmlUi::pulpInput
{
	using namespace pulp::native;
	using KI = Rml::Input::KeyIdentifier;

	int toRmlModifiers(const uint32_t _modifiers)
	{
		int m = 0;
		if (_modifiers & modifier_control)
			m |= Rml::Input::KM_CTRL;
		if (_modifiers & modifier_shift)
			m |= Rml::Input::KM_SHIFT;
		if (_modifiers & modifier_option)
			m |= Rml::Input::KM_ALT;
		if (_modifiers & modifier_command)
			m |= Rml::Input::KM_META;
		return m;
	}

	int toRmlMouseButton(const PointerEvent& _event)
	{
		// upstream reads the buttons held: right first, then middle, otherwise left
		const auto held = _event.buttons_held | (_event.button_number >= 0 ? (1u << _event.button_number) : 0u);
		if (_event.button == PointerButton::right || (held & (1u << 1)))
			return 1;
		if (_event.button == PointerButton::middle || (held & (1u << 2)))
			return 2;
		return 0;
	}

	KI toRmlKey(const Key _key)
	{
		switch (_key)
		{
		case Key::space: return KI::KI_SPACE;
		case Key::enter: return KI::KI_RETURN;
		case Key::keypad_enter: return KI::KI_RETURN;
		case Key::escape: return KI::KI_ESCAPE;
		case Key::backspace: return KI::KI_BACK;
		case Key::delete_forward: return KI::KI_DELETE;
		case Key::help: return KI::KI_INSERT;
		case Key::tab: return KI::KI_TAB;
		case Key::left: return KI::KI_LEFT;
		case Key::right: return KI::KI_RIGHT;
		case Key::up: return KI::KI_UP;
		case Key::down: return KI::KI_DOWN;
		case Key::home: return KI::KI_HOME;
		case Key::end: return KI::KI_END;
		case Key::page_up: return KI::KI_PRIOR;
		case Key::page_down: return KI::KI_NEXT;
		case Key::keypad_plus: return KI::KI_ADD;
		case Key::keypad_minus: return KI::KI_SUBTRACT;
		case Key::keypad_multiply: return KI::KI_MULTIPLY;
		case Key::keypad_divide: return KI::KI_DIVIDE;
		case Key::keypad_comma: return KI::KI_SEPARATOR;
		case Key::keypad_decimal: return KI::KI_DECIMAL;
		case Key::keypad_equals: return KI::KI_OEM_NEC_EQUAL;
		case Key::keypad_clear: return KI::KI_DELETE;
		case Key::semicolon: return KI::KI_OEM_1;
		case Key::left_bracket: return KI::KI_OEM_4;
		case Key::minus: return KI::KI_OEM_MINUS;
		case Key::equal: return KI::KI_OEM_PLUS;
		default: break;
		}
		if (_key >= Key::a && _key <= Key::z)
			return static_cast<KI>(KI::KI_A + (static_cast<int>(_key) - static_cast<int>(Key::a)));
		if (_key >= Key::digit_0 && _key <= Key::digit_9)
			return static_cast<KI>(KI::KI_0 + (static_cast<int>(_key) - static_cast<int>(Key::digit_0)));
		if (_key >= Key::f1 && _key <= Key::f24)
			return static_cast<KI>(KI::KI_F1 + (static_cast<int>(_key) - static_cast<int>(Key::f1)));
		if (_key >= Key::keypad_0 && _key <= Key::keypad_9)
			return static_cast<KI>(KI::KI_NUMPAD0 + (static_cast<int>(_key) - static_cast<int>(Key::keypad_0)));
		return KI::KI_UNKNOWN;
	}

	Rml::Vector2f toRmlWheel(const WheelEvent& _event)
	{
		// RmlUi scrolls 80 dp per unit. A trackpad reports points, so points / 80 tracks the
		// fingers; a wheel reports lines, one unit per detent. Pulp's dy is positive when
		// content moves down, i.e. a scroll up, where RmlUi wants a negative delta.
		constexpr float unitScrollLength = 80.0f;
		constexpr float maxUnitsPerEvent = 10.0f;
		auto units = [&](const double _d)
		{
			if (_d == 0.0)
				return 0.0f;
			const auto u = _event.precise ? static_cast<float>(_d) / unitScrollLength : static_cast<float>(_d);
			return std::clamp(-u, -maxUnitsPerEvent, maxUnitsPerEvent);
		};
		return {units(_event.dx), units(_event.dy)};
	}

	std::string textForKey(const KeyEvent& _event, const bool _focusIsTextArea)
	{
		if (_event.kind != KeyKind::down)
			return {};
		if ((_event.key == Key::enter || _event.key == Key::keypad_enter) && _focusIsTextArea)
			return "\n";
		if (_event.modifiers & (modifier_command | modifier_control))
			return {};
		const auto& c = _event.characters;
		if (c.empty())
			return {};
		// printable: not a control character and not a private-use function key
		const auto first = static_cast<unsigned char>(c[0]);
		if (first < 0x20 || first == 0x7f)
			return {};
		if (c.size() >= 3 && first == 0xef && static_cast<unsigned char>(c[1]) >= 0x9c && static_cast<unsigned char>(c[1]) <= 0x9f)
			return {};	// U+F700-U+F8FF, AppKit's function-key characters
		return c;
	}

	bool characterFollowsKey(const KeyEvent& _event)
	{
		if (_event.kind != KeyKind::down || !_event.characters.empty())
			return false;
		if (_event.modifiers & (modifier_command | modifier_control))
			return false;
		const auto k = _event.key;
		const auto in = [k](const Key _first, const Key _last) { return k >= _first && k <= _last; };
		return in(Key::a, Key::space) || in(Key::minus, Key::slash) || in(Key::keypad_0, Key::keypad_9) ||
			in(Key::keypad_decimal, Key::keypad_equals) || k == Key::keypad_comma;
	}
}
