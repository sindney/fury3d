#ifndef _FURY_PLATFORM_TYPES_H_
#define _FURY_PLATFORM_TYPES_H_

#include <cstdint>
#include <string>

namespace fury
{
	enum class Key : int
	{
		Unknown = -1,
		A = 0, B, C, D, E, F, G, H, I, J, K, L, M,
		N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
		Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
		Escape,
		LControl, LShift, LAlt, LSystem,
		RControl, RShift, RAlt, RSystem,
		Menu, LBracket, RBracket, Semicolon, Comma, Period, Apostrophe,
		Slash, Backslash, Grave, Equal, Hyphen, Space, Enter, Backspace, Tab,
		PageUp, PageDown, End, Home, Insert, Delete,
		Add, Subtract, Multiply, Divide,
		Left, Right, Up, Down,
		Numpad0, Numpad1, Numpad2, Numpad3, Numpad4,
		Numpad5, Numpad6, Numpad7, Numpad8, Numpad9,
		F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12, F13, F14, F15,
		Pause
	};

	inline constexpr int KeyCount = static_cast<int>(Key::Pause) + 1;

	constexpr bool IsValidKey(Key key)
	{
		return static_cast<int>(key) >= 0 && static_cast<int>(key) < KeyCount;
	}

	Key KeyFromScriptValue(int value);
	int KeyToScriptValue(Key key);

	enum class MouseButton : int
	{
		Unknown = -1,
		Left = 0,
		Right,
		Middle,
		Extra1,
		Extra2
	};

	inline constexpr int MouseButtonCount = static_cast<int>(MouseButton::Extra2) + 1;

	constexpr bool IsValidMouseButton(MouseButton button)
	{
		return static_cast<int>(button) >= 0 && static_cast<int>(button) < MouseButtonCount;
	}

	MouseButton MouseButtonFromScriptValue(int value);
	int MouseButtonToScriptValue(MouseButton button);

	enum KeyModifier : unsigned int
	{
		KeyModifierNone = 0,
		KeyModifierAlt = 1 << 0,
		KeyModifierControl = 1 << 1,
		KeyModifierShift = 1 << 2,
		KeyModifierSystem = 1 << 3
	};

	struct PlatformPoint
	{
		int X = 0;
		int Y = 0;
	};

	struct WindowSize
	{
		unsigned int Width = 0;
		unsigned int Height = 0;
	};

	enum class PlatformEventType
	{
		None,
		Closed,
		Resized,
		FocusLost,
		FocusGained,
		MouseEntered,
		MouseLeft,
		KeyPressed,
		KeyReleased,
		TextEntered,
		MouseMoved,
		MouseButtonPressed,
		MouseButtonReleased,
		MouseWheelScrolled
	};

	struct PlatformEvent
	{
		PlatformEventType Type = PlatformEventType::None;
		Key KeyCode = Key::Unknown;
		MouseButton Button = MouseButton::Unknown;
		PlatformPoint Position;
		WindowSize Size;
		float WheelX = 0.0f;
		float WheelY = 0.0f;
		uint32_t Unicode = 0;
		unsigned int Modifiers = KeyModifierNone;
		bool Repeat = false;
	};

	enum class NativeWindowType
	{
		None,
		Win32,
		Cocoa,
		X11,
		Wayland
	};

	struct NativeWindowDesc
	{
		NativeWindowType Type = NativeWindowType::None;
		uintptr_t Window = 0;
		void* View = nullptr;
		void* Layer = nullptr;
		void* Display = nullptr;
		void* Instance = nullptr;
	};

	enum class WindowGraphicsApi
	{
		None,
		OpenGL
	};

	struct WindowCreateDesc
	{
		std::string Title;
		WindowSize Size{ 1280, 720 };
		PlatformPoint Position{ 0, 0 };
		bool HasPosition = false;
		WindowGraphicsApi GraphicsApi = WindowGraphicsApi::None;
		bool Resizable = true;
		bool Decorated = true;
		bool Visible = true;
		unsigned int DepthBits = 24;
		unsigned int StencilBits = 8;
		unsigned int AntialiasingLevel = 0;
	};

	inline constexpr unsigned int JoystickCount = 8;
	inline constexpr unsigned int JoystickButtonCount = 32;
	inline constexpr unsigned int JoystickAxisCount = 8;

	struct PlatformJoystickState
	{
		bool Connected = false;
		unsigned int ButtonCount = 0;
		bool Buttons[JoystickButtonCount] = {};
		bool AxisPresent[JoystickAxisCount] = {};
		float Axes[JoystickAxisCount] = {};
	};
}

#endif
