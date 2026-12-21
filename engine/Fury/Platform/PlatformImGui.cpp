#include "Fury/Platform/PlatformImGui.h"
#include "Fury/Platform/PlatformWindow.h"

#include <cstring>

#ifndef FURY_WINDOW_BACKEND_SDL
#define FURY_WINDOW_BACKEND_SDL 0
#endif

namespace fury
{
	bool InitializeSFMLImGuiPlatform(PlatformWindow* window);
	void ShutdownSFMLImGuiPlatform(PlatformWindow* window);
	void NewSFMLImGuiPlatformFrame(PlatformWindow* window, float deltaTime);
	void ProcessSFMLImGuiPlatformEvent(PlatformWindow* window, const PlatformEvent& event);
#if FURY_WINDOW_BACKEND_SDL
	bool InitializeSDLImGuiPlatform(PlatformWindow* window);
	void ShutdownSDLImGuiPlatform(PlatformWindow* window);
	void NewSDLImGuiPlatformFrame(PlatformWindow* window, float deltaTime);
	void ProcessSDLImGuiPlatformEvent(PlatformWindow* window, const PlatformEvent& event);
#endif

	namespace
	{
		bool IsSDL(PlatformWindow* window)
		{
			return window != nullptr && std::strcmp(window->GetBackendName(), "sdl") == 0;
		}
	}

	bool InitializeImGuiPlatform(PlatformWindow* window)
	{
#if FURY_WINDOW_BACKEND_SDL
		if (IsSDL(window)) return InitializeSDLImGuiPlatform(window);
#endif
		return InitializeSFMLImGuiPlatform(window);
	}

	void ShutdownImGuiPlatform(PlatformWindow* window)
	{
#if FURY_WINDOW_BACKEND_SDL
		if (IsSDL(window))
		{
			ShutdownSDLImGuiPlatform(window);
			return;
		}
#endif
		ShutdownSFMLImGuiPlatform(window);
	}

	void NewImGuiPlatformFrame(PlatformWindow* window, float deltaTime)
	{
#if FURY_WINDOW_BACKEND_SDL
		if (IsSDL(window))
		{
			NewSDLImGuiPlatformFrame(window, deltaTime);
			return;
		}
#endif
		NewSFMLImGuiPlatformFrame(window, deltaTime);
	}

	void ProcessImGuiPlatformEvent(PlatformWindow* window, const PlatformEvent& event)
	{
#if FURY_WINDOW_BACKEND_SDL
		if (IsSDL(window))
		{
			ProcessSDLImGuiPlatformEvent(window, event);
			return;
		}
#endif
		ProcessSFMLImGuiPlatformEvent(window, event);
	}
}
