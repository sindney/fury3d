#include "Fury/Platform/NullPlatformWindow.h"
#include "Fury/BrandingData.h"
#include "Fury/InputUtil.h"
#include "Fury/JoyInputUtil.h"

#include <cstring>
#include <iostream>
#include <optional>
#include <string>

namespace fury
{
	std::unique_ptr<PlatformWindow> CreateSFMLPlatformWindow()
	{
		return nullptr;
	}
}

namespace
{
	using namespace fury;

	int failures = 0;
	int keyEvents = 0;
	int mouseEvents = 0;
	int focusEvents = 0;
	int focusValue = -1;
	PlatformPoint seededPosition;

	void CountKey(Key) { ++keyEvents; }
	void CountMouseMove(int x, int y) { ++mouseEvents; seededPosition = { x, y }; }
	void CountFocus(bool focused) { ++focusEvents; focusValue = focused ? 1 : 0; }

	void Check(bool condition, const char* expression)
	{
		if (condition) return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	void TestBrandingAssets()
	{
		const auto pngWidth = [](const unsigned char* data) -> unsigned int {
			return (static_cast<unsigned int>(data[16]) << 24) | (static_cast<unsigned int>(data[17]) << 16)
				| (static_cast<unsigned int>(data[18]) << 8) | static_cast<unsigned int>(data[19]);
		};
		const unsigned char expectedMagic[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
		const size_t logoSize = sizeof(fury::branding::kBrandLogoPng);
		CHECK(sizeof(fury::branding::kBrandIconPng) > 33);
		CHECK(logoSize > 33);
		const bool iconMagic = sizeof(fury::branding::kBrandIconPng) > 33
			&& std::memcmp(fury::branding::kBrandIconPng, expectedMagic, 8) == 0;
		const bool logoMagic = logoSize > 33
			&& std::memcmp(fury::branding::kBrandLogoPng, expectedMagic, 8) == 0;
		CHECK(iconMagic);
		CHECK(logoMagic);
		if (iconMagic)
			CHECK(pngWidth(fury::branding::kBrandIconPng) == 256);
		if (logoMagic)
			CHECK(pngWidth(fury::branding::kBrandLogoPng) == 512);
	}

	void TestCanonicalKeys()
	{
		CHECK(KeyCount == 101);
		CHECK(static_cast<int>(Key::A) == 0);
		CHECK(static_cast<int>(Key::W) == 22);
		CHECK(static_cast<int>(Key::Pause) == 100);
		CHECK(IsValidKey(Key::W));
		CHECK(!IsValidKey(Key::Unknown));
		CHECK(!IsValidKey(static_cast<Key>(KeyCount)));
		CHECK(!IsValidKey(static_cast<Key>(-100)));
		CHECK(IsValidMouseButton(MouseButton::Extra2));
		CHECK(!IsValidMouseButton(MouseButton::Unknown));
		CHECK(!IsValidMouseButton(static_cast<MouseButton>(MouseButtonCount)));
		for (int value = 0; value < KeyCount; ++value)
			CHECK(KeyToScriptValue(KeyFromScriptValue(value)) == value);
		CHECK(KeyToScriptValue(Key::Space) == 57);
		CHECK(KeyToScriptValue(Key::F11) == 95);
		CHECK(KeyToScriptValue(Key::Pause) == 100);
		CHECK(KeyFromScriptValue(-1) == Key::Unknown);
		CHECK(KeyFromScriptValue(KeyCount) == Key::Unknown);
		CHECK(KeyToScriptValue(Key::Unknown) == -1);
		for (int value = 0; value < MouseButtonCount; ++value)
			CHECK(MouseButtonToScriptValue(MouseButtonFromScriptValue(value)) == value);
		CHECK(MouseButtonFromScriptValue(MouseButtonCount) == MouseButton::Unknown);
	}

	void TestBackendSelection()
	{
		CHECK(ResolveWindowBackend(std::nullopt, std::nullopt).Backend == WindowBackend::SFML);
		CHECK(ResolveWindowBackend(std::nullopt, std::string("sdl")).Requested == "sdl");
		CHECK(ResolveWindowBackend(std::string("sfml"), std::string("sdl")).Backend == WindowBackend::SFML);
		WindowBackendSelection unknown = ResolveWindowBackend(std::string("unknown"), std::string("sdl"));
		CHECK(unknown.Backend == WindowBackend::SFML);
		CHECK(unknown.Warning.find("unknown") != std::string::npos);
#if !FURY_WINDOW_BACKEND_SDL
		WindowBackendSelection unavailable = ResolveWindowBackend(std::string("sdl"), std::nullopt);
		CHECK(unavailable.Backend == WindowBackend::SFML);
		CHECK(unavailable.Warning.find("not compiled") != std::string::npos);
#endif
	}

	void TestCanonicalInput()
	{
		InputUtil input(640, 360);
		keyEvents = mouseEvents = focusEvents = 0;
		focusValue = -1;
		seededPosition = {};
		input.OnKeyDown->Connect(&CountKey);
		input.OnMouseMove->Connect(&CountMouseMove);
		input.OnWindowFocus->Connect(&CountFocus);

		PlatformEvent key;
		key.Type = PlatformEventType::KeyPressed;
		key.KeyCode = Key::W;
		CHECK(input.ApplyKeyEvent(key));
		CHECK(input.GetKeyDown(Key::W));
		CHECK(keyEvents == 1);
		key.KeyCode = Key::Unknown;
		CHECK(!input.ApplyKeyEvent(key));
		CHECK(keyEvents == 1);
		key.KeyCode = static_cast<Key>(KeyCount);
		CHECK(!input.ApplyKeyEvent(key));
		CHECK(keyEvents == 1);
		key.KeyCode = Key::W;
		key.Type = PlatformEventType::KeyReleased;
		CHECK(input.ApplyKeyEvent(key));
		CHECK(!input.GetKeyDown(Key::W));

		PlatformEvent button;
		button.Type = PlatformEventType::MouseButtonPressed;
		button.Button = MouseButton::Unknown;
		CHECK(!input.ApplyMouseButtonEvent(button));
		CHECK(!input.GetMouseDown());
		button.Button = MouseButton::Left;
		CHECK(input.ApplyMouseButtonEvent(button));
		CHECK(input.GetMouseDown(MouseButton::Left));

		NullPlatformWindow window;
		WindowCreateDesc desc;
		desc.Size = { 640, 360 };
		CHECK(window.Create(desc));
		window.SetMouseCursorPosition({ 17, 29 });
		key.Type = PlatformEventType::KeyPressed;
		key.KeyCode = Key::W;
		CHECK(input.ApplyKeyEvent(key));
		PlatformEvent focus;
		focus.Type = PlatformEventType::FocusGained;
		CHECK(input.HandleFocusEvent(focus, window));
		CHECK(input.GetWindowFocused());
		CHECK(!input.GetKeyDown(Key::W));
		CHECK(!input.GetMouseDown(MouseButton::Left));
		CHECK(input.GetMousePosition().first == 17);
		CHECK(input.GetMousePosition().second == 29);
		CHECK(mouseEvents == 1);
		CHECK(focusEvents == 1);
		CHECK(focusValue == 1);
		CHECK(seededPosition.X == 17 && seededPosition.Y == 29);

		CHECK(input.HandleFocusEvent(focus, window));
		CHECK(mouseEvents == 1);
		CHECK(focusEvents == 2);
		CHECK(input.ApplyKeyEvent(key));
		focus.Type = PlatformEventType::FocusLost;
		CHECK(input.HandleFocusEvent(focus, window));
		CHECK(!input.GetWindowFocused());
		CHECK(!input.GetKeyDown(Key::W));
		CHECK(focusEvents == 3 && focusValue == 0);
		window.SetMouseCursorPosition({ 41, 53 });
		focus.Type = PlatformEventType::FocusGained;
		CHECK(input.HandleFocusEvent(focus, window));
		CHECK(mouseEvents == 2);
		CHECK(focusEvents == 4);
		CHECK(seededPosition.X == 41 && seededPosition.Y == 53);
	}

	void TestDisconnectedJoysticks()
	{
		JoyInputUtil input;
		input.PollState();
		CHECK(!input.IsConnected(0));
		CHECK(!input.IsConnected(JoyInputUtil::MaxJoysticks));
		CHECK(input.GetButtonCount(0) == 0);
		CHECK(!input.IsButtonDown(0, 0));
		CHECK(!input.WasButtonPressed(0, 0));
		CHECK(input.GetAxis(0, 0) == 0.0f);
		CHECK(!input.IsButtonDown(0, JoyInputUtil::MaxButtons));
		CHECK(input.GetAxis(0, JoyInputUtil::MaxAxes) == 0.0f);

		NullPlatformWindow window;
		input.BindWindow(&window);
		input.PollState();
		CHECK(!input.IsConnected(0));
		CHECK(input.GetButtonCount(0) == 0);
		input.BindWindow(nullptr);
	}

	void TestNullWindow()
	{
		NullPlatformWindow window;
		CHECK(!window.IsOpen());
		CHECK(window.GetGLContext() == nullptr);
		CHECK(window.GetNativeWindowDesc().Type == NativeWindowType::None);
		CHECK(window.GetMousePosition().X == 0);
		CHECK(window.GetMousePosition().Y == 0);
		CHECK(window.GetClipboardText().empty());

		WindowCreateDesc desc;
		desc.Size = { 640, 360 };
		CHECK(window.Create(desc));
		CHECK(window.IsOpen());
		CHECK(window.GetSize().Width == 640);
		CHECK(window.GetDrawableSize().Height == 360);
		window.SetDrawableSize({ 1280, 720 });
		window.SetDisplayScale(2.0f);
		CHECK(window.GetSize().Width == 640);
		CHECK(window.GetDrawableSize().Width == 1280);
		CHECK(window.GetDisplayScale() == 2.0f);

		window.SetMouseCursorPosition({ 17, 29 });
		CHECK(window.GetMousePosition().X == 17);
		CHECK(window.GetMousePosition().Y == 29);
		window.SetClipboardText("canonical");
		CHECK(window.GetClipboardText() == "canonical");

		PlatformEvent focus;
		focus.Type = PlatformEventType::FocusGained;
		window.PushEvent(focus);
		PlatformEvent received;
		CHECK(window.PollEvent(received));
		CHECK(received.Type == PlatformEventType::FocusGained);
		CHECK(!window.PollEvent(received));
		window.Close();
		CHECK(!window.IsOpen());
	}
}

int main()
{
	TestCanonicalKeys();
	TestBackendSelection();
	TestCanonicalInput();
	TestDisconnectedJoysticks();
	TestNullWindow();
	TestBrandingAssets();
	if (failures != 0)
		std::cerr << failures << " platform window tests failed" << std::endl;
	return failures == 0 ? 0 : 1;
}
