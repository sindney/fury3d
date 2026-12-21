#include "Fury/Platform/SDLPlatformWindow.h"

#include <SDL.h>

#include <iostream>
#include <string>
#include <vector>

#include <RmlUi/Core.h>

#include "Fury/GameUI.h"

namespace fury
{
	namespace
	{
		bool PollFor(PlatformWindow& window, PlatformEventType type, PlatformEvent& out, bool forwardUI = false)
		{
			for (int i = 0; i < 64; ++i)
			{
				SDL_PumpEvents();
				PlatformEvent event;
				while (window.PollEvent(event))
				{
					if (forwardUI) GameUI::HandleEvent(event);
					if (event.Type == type)
					{
						out = event;
						return true;
					}
				}
			}
			return false;
		}

		void DrainEvents(PlatformWindow& window, bool forwardUI)
		{
			SDL_PumpEvents();
			PlatformEvent event;
			while (window.PollEvent(event))
			{
				if (forwardUI) GameUI::HandleEvent(event);
			}
		}

		void PushWindowEvent(Uint8 event, Sint32 data1 = 0, Sint32 data2 = 0)
		{
			SDL_Event native;
			SDL_zerop(&native);
			native.type = SDL_WINDOWEVENT;
			native.window.event = event;
			native.window.data1 = data1;
			native.window.data2 = data2;
			SDL_PushEvent(&native);
		}
	}

	int RunSDLInputSmokeTest()
	{
		auto window = std::make_unique<SDLPlatformWindow>();
		WindowCreateDesc desc;
		desc.Title = "Fury3d-sdl-input-smoke";
		desc.Size = { 640, 360 };
		desc.GraphicsApi = WindowGraphicsApi::OpenGL;
		if (window == nullptr || !window->Create(desc))
		{
			std::cerr << "sdl-input-smoke: window creation failed\n";
			return 1;
		}
		auto fail = [&](const char* message) {
			std::cerr << "sdl-input-smoke: " << message << "\n";
			GameUI::Shutdown();
			window->Close();
			return 1;
		};

		SDL_Event native;
		SDL_zerop(&native);
		native.type = SDL_KEYDOWN;
		native.key.repeat = 1;
		native.key.keysym.sym = SDLK_w;
		native.key.keysym.mod = KMOD_SHIFT;
		SDL_PushEvent(&native);
		PlatformEvent event;
		if (!PollFor(*window, PlatformEventType::KeyPressed, event)) return fail("key event missing");
		if (event.KeyCode != Key::W || !event.Repeat || (event.Modifiers & KeyModifierShift) == 0)
			return fail("key repeat or modifier mismatch");

		SDL_zerop(&native);
		native.type = SDL_TEXTINPUT;
		SDL_strlcpy(native.text.text, "\xe6\xb0\xb4", sizeof(native.text.text));
		SDL_PushEvent(&native);
		if (!PollFor(*window, PlatformEventType::TextEntered, event)) return fail("text event missing");
		if (event.Unicode != 0x6c34) return fail("Unicode mismatch");

		PushWindowEvent(SDL_WINDOWEVENT_FOCUS_LOST);
		if (!PollFor(*window, PlatformEventType::FocusLost, event)) return fail("focus loss missing");
		PushWindowEvent(SDL_WINDOWEVENT_FOCUS_GAINED);
		if (!PollFor(*window, PlatformEventType::FocusGained, event)) return fail("focus gain missing");
		PushWindowEvent(SDL_WINDOWEVENT_SIZE_CHANGED, 800, 450);
		if (!PollFor(*window, PlatformEventType::Resized, event)) return fail("resize missing");
		if (event.Size.Width != 800 || event.Size.Height != 450) return fail("resize dimensions mismatch");
		window->SetSize(event.Size);
		if (window->GetSize().Width != 800 || window->GetDrawableSize().Width < 800 || window->GetDisplayScale() <= 0.0f)
			return fail("logical/drawable size mismatch");
		PushWindowEvent(SDL_WINDOWEVENT_DISPLAY_CHANGED, 0, 0);
		if (!PollFor(*window, PlatformEventType::Resized, event)) return fail("display-scale event missing");

		window->SetMouseCursorGrabbed(true);
		window->SetMouseCursorPosition({ 33, 44 });
		SDL_PumpEvents();
		const PlatformPoint mouse = window->GetMousePosition();
		window->SetMouseCursorGrabbed(false);
		if (mouse.X != 33 || mouse.Y != 44) return fail("cursor warp mismatch");
		window->SetMouseCursorVisible(false);
		if (SDL_ShowCursor(SDL_QUERY) != SDL_DISABLE) return fail("cursor hide failed");
		window->SetMouseCursorVisible(true);
		window->SetClipboardText("sdl-\xe6\xb0\xb4");
		if (window->GetClipboardText() != "sdl-\xe6\xb0\xb4") return fail("clipboard mismatch");

		if (!GameUI::Initialize(window.get(), 1.0f)) return fail("RmlUi initialization failed");
		Rml::Context* context = GameUI::GetContext();
		Rml::ElementDocument* document = context->CreateDocument();
		document->SetInnerRML(
			"<rml><body style=\"margin:0;\"><button id=\"capture\" "
			"style=\"position:absolute; display:block; left:10px; top:10px; width:100px; height:40px;\"></button></body></rml>");
		document->Show();
		context->Update();

		SDL_zerop(&native);
		native.type = SDL_MOUSEMOTION;
		native.motion.x = 20;
		native.motion.y = 20;
		SDL_PushEvent(&native);
		DrainEvents(*window, true);
		context->Update();
		if (!GameUI::WantCaptureMouse()) return fail("RmlUi capture missing");

		SDL_zerop(&native);
		native.type = SDL_MOUSEMOTION;
		native.motion.x = 600;
		native.motion.y = 340;
		SDL_PushEvent(&native);
		DrainEvents(*window, true);
		context->Update();
		if (GameUI::WantCaptureMouse())
		{
			Rml::Element* hover = context->GetHoverElement();
			std::cerr << "sdl-input-smoke: unexpected hover "
				<< (hover != nullptr ? hover->GetTagName().c_str() : "null") << "#"
				<< (hover != nullptr ? hover->GetId().c_str() : "") << "\n";
			return fail("RmlUi background captured unexpectedly");
		}

		GameUI::Shutdown();
		window->Close();
		std::cout << "sdl-input-smoke: PASS\n";
		return 0;
	}
}
