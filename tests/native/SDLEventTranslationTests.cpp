#include "Fury/Platform/SDLEventTranslation.h"

#include <SDL.h>

#include <iostream>
#include <vector>

namespace
{
	using namespace fury;

	int failures = 0;

	void Check(bool condition, const char* expression)
	{
		if (condition) return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	void TestKeys()
	{
		for (int value = 0; value < KeyCount; ++value)
		{
			PlatformEvent source;
			source.Type = PlatformEventType::KeyPressed;
			source.KeyCode = static_cast<Key>(value);
			source.Modifiers = KeyModifierShift | KeyModifierControl;
			source.Repeat = true;
			SDL_Event native;
			CHECK(CanonicalToSDLEvent(source, 7, native));
			std::vector<PlatformEvent> translated;
			CHECK(TranslateSDLEvent(native, 0, translated));
			CHECK(translated.size() == 1);
			CHECK(translated[0].Type == PlatformEventType::KeyPressed);
			CHECK(translated[0].KeyCode == source.KeyCode);
			CHECK(translated[0].Repeat);
			CHECK((translated[0].Modifiers & KeyModifierShift) != 0);
			CHECK((translated[0].Modifiers & KeyModifierControl) != 0);
		}

		SDL_Event native;
		SDL_zerop(&native);
		native.type = SDL_KEYDOWN;
		native.key.keysym.sym = SDLK_UNKNOWN;
		std::vector<PlatformEvent> translated;
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated.size() == 1 && translated[0].KeyCode == Key::Unknown);
		native.key.keysym.sym = static_cast<SDL_Keycode>(0x3fffffff);
		translated.clear();
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated.size() == 1 && translated[0].KeyCode == Key::Unknown);
	}

	void TestMouseAndWheel()
	{
		for (int value = 0; value < MouseButtonCount; ++value)
		{
			PlatformEvent source;
			source.Type = PlatformEventType::MouseButtonPressed;
			source.Button = static_cast<MouseButton>(value);
			source.Position = { 12, 34 };
			SDL_Event native;
			CHECK(CanonicalToSDLEvent(source, 1, native));
			std::vector<PlatformEvent> translated;
			CHECK(TranslateSDLEvent(native, KMOD_ALT, translated));
			CHECK(translated.size() == 1);
			CHECK(translated[0].Button == source.Button);
			CHECK(translated[0].Position.X == 12 && translated[0].Position.Y == 34);
			CHECK((translated[0].Modifiers & KeyModifierAlt) != 0);
		}

		SDL_Event native;
		SDL_zerop(&native);
		native.type = SDL_MOUSEWHEEL;
		native.wheel.preciseX = 1.25f;
		native.wheel.preciseY = -3.5f;
		native.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
		std::vector<PlatformEvent> translated;
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated.size() == 1);
		CHECK(translated[0].WheelX == -1.25f);
		CHECK(translated[0].WheelY == -3.5f);
		native.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
		translated.clear();
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated[0].WheelX == 1.25f);
		CHECK(translated[0].WheelY == 3.5f);

		SDL_zerop(&native);
		native.type = SDL_MOUSEMOTION;
		native.motion.x = 91;
		native.motion.y = 82;
		translated.clear();
		CHECK(TranslateSDLEvent(native, KMOD_GUI, translated));
		CHECK(translated[0].Type == PlatformEventType::MouseMoved);
		CHECK(translated[0].Position.X == 91 && translated[0].Position.Y == 82);
		CHECK((translated[0].Modifiers & KeyModifierSystem) != 0);
	}

	void TestText()
	{
		SDL_Event native;
		SDL_zerop(&native);
		native.type = SDL_TEXTINPUT;
		SDL_strlcpy(native.text.text, "A\xe6\xb0\xb4\xf0\x9f\x98\x80", sizeof(native.text.text));
		std::vector<PlatformEvent> translated;
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated.size() == 3);
		CHECK(translated[0].Unicode == 0x41);
		CHECK(translated[1].Unicode == 0x6c34);
		CHECK(translated[2].Unicode == 0x1f600);
		for (const PlatformEvent& event : translated)
			CHECK(event.Type == PlatformEventType::TextEntered);

		for (const PlatformEvent& source : translated)
		{
			SDL_Event encoded;
			CHECK(CanonicalToSDLEvent(source, 1, encoded));
			std::vector<PlatformEvent> roundtrip;
			CHECK(TranslateSDLEvent(encoded, 0, roundtrip));
			CHECK(roundtrip.size() == 1 && roundtrip[0].Unicode == source.Unicode);
		}
	}

	void TestWindowEvents()
	{
		SDL_Event native;
		SDL_zerop(&native);
		native.type = SDL_WINDOWEVENT;
		native.window.event = SDL_WINDOWEVENT_SIZE_CHANGED;
		native.window.data1 = 1280;
		native.window.data2 = 720;
		std::vector<PlatformEvent> translated;
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated.size() == 1 && translated[0].Type == PlatformEventType::Resized);
		CHECK(translated[0].Size.Width == 1280 && translated[0].Size.Height == 720);

		native.window.event = SDL_WINDOWEVENT_RESIZED;
		native.window.data1 = 800;
		native.window.data2 = 450;
		translated.clear();
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated.size() == 1 && translated[0].Type == PlatformEventType::Resized);
		CHECK(translated[0].Size.Width == 800 && translated[0].Size.Height == 450);

		native.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
		translated.clear();
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated[0].Type == PlatformEventType::FocusLost);
		native.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
		translated.clear();
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated[0].Type == PlatformEventType::FocusGained);
		native.window.event = SDL_WINDOWEVENT_ENTER;
		translated.clear();
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated[0].Type == PlatformEventType::MouseEntered);
		native.window.event = SDL_WINDOWEVENT_LEAVE;
		translated.clear();
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated[0].Type == PlatformEventType::MouseLeft);
		native.window.event = SDL_WINDOWEVENT_DISPLAY_CHANGED;
		translated.clear();
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated[0].Type == PlatformEventType::Resized && translated[0].Size.Width == 0);

		SDL_zerop(&native);
		native.type = SDL_QUIT;
		translated.clear();
		CHECK(TranslateSDLEvent(native, 0, translated));
		CHECK(translated.size() == 1 && translated[0].Type == PlatformEventType::Closed);
	}
}

int main()
{
	TestKeys();
	TestMouseAndWheel();
	TestText();
	TestWindowEvents();
	if (failures != 0)
		std::cerr << failures << " SDL event tests failed" << std::endl;
	return failures == 0 ? 0 : 1;
}
