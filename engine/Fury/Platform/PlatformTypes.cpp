#include "Fury/Platform/PlatformTypes.h"

#include <array>

namespace fury
{
	namespace
	{
		constexpr std::array<Key, KeyCount> ScriptKeys = {
			Key::A, Key::B, Key::C, Key::D, Key::E, Key::F, Key::G, Key::H, Key::I, Key::J,
			Key::K, Key::L, Key::M, Key::N, Key::O, Key::P, Key::Q, Key::R, Key::S, Key::T,
			Key::U, Key::V, Key::W, Key::X, Key::Y, Key::Z,
			Key::Num0, Key::Num1, Key::Num2, Key::Num3, Key::Num4,
			Key::Num5, Key::Num6, Key::Num7, Key::Num8, Key::Num9,
			Key::Escape, Key::LControl, Key::LShift, Key::LAlt, Key::LSystem,
			Key::RControl, Key::RShift, Key::RAlt, Key::RSystem,
			Key::Menu, Key::LBracket, Key::RBracket, Key::Semicolon, Key::Comma, Key::Period,
			Key::Apostrophe, Key::Slash, Key::Backslash, Key::Grave, Key::Equal, Key::Hyphen,
			Key::Space, Key::Enter, Key::Backspace, Key::Tab, Key::PageUp, Key::PageDown,
			Key::End, Key::Home, Key::Insert, Key::Delete, Key::Add, Key::Subtract,
			Key::Multiply, Key::Divide, Key::Left, Key::Right, Key::Up, Key::Down,
			Key::Numpad0, Key::Numpad1, Key::Numpad2, Key::Numpad3, Key::Numpad4,
			Key::Numpad5, Key::Numpad6, Key::Numpad7, Key::Numpad8, Key::Numpad9,
			Key::F1, Key::F2, Key::F3, Key::F4, Key::F5, Key::F6, Key::F7, Key::F8,
			Key::F9, Key::F10, Key::F11, Key::F12, Key::F13, Key::F14, Key::F15, Key::Pause
		};

		constexpr std::array<int, KeyCount> ScriptKeyValues = {
			0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
			20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39,
			40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59,
			60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79,
			80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 98, 99, 100
		};

		constexpr std::array<MouseButton, MouseButtonCount> ScriptButtons = {
			MouseButton::Left, MouseButton::Right, MouseButton::Middle, MouseButton::Extra1, MouseButton::Extra2
		};

		constexpr std::array<int, MouseButtonCount> ScriptButtonValues = { 0, 1, 2, 3, 4 };
	}

	Key KeyFromScriptValue(int value)
	{
		return value >= 0 && value < KeyCount ? ScriptKeys[static_cast<size_t>(value)] : Key::Unknown;
	}

	int KeyToScriptValue(Key key)
	{
		return IsValidKey(key) ? ScriptKeyValues[static_cast<size_t>(key)] : -1;
	}

	MouseButton MouseButtonFromScriptValue(int value)
	{
		return value >= 0 && value < MouseButtonCount
			? ScriptButtons[static_cast<size_t>(value)] : MouseButton::Unknown;
	}

	int MouseButtonToScriptValue(MouseButton button)
	{
		return IsValidMouseButton(button) ? ScriptButtonValues[static_cast<size_t>(button)] : -1;
	}
}
