#include "Fury/Platform/PlatformWindow.h"

#ifndef FURY_WINDOW_BACKEND_SDL
#define FURY_WINDOW_BACKEND_SDL 0
#endif

namespace fury
{
	std::unique_ptr<PlatformWindow> CreateSFMLPlatformWindow();
#if FURY_WINDOW_BACKEND_SDL
	std::unique_ptr<PlatformWindow> CreateSDLPlatformWindow();
#endif

	const char* WindowBackendName(WindowBackend backend)
	{
		switch (backend)
		{
		case WindowBackend::SFML:
			return "sfml";
		case WindowBackend::SDL:
			return "sdl";
		}
		return "unknown";
	}

	bool IsWindowBackendCompiled(WindowBackend backend)
	{
		if (backend == WindowBackend::SFML)
			return PLATFORM_EMSCRIPTEN == 0;
#if FURY_WINDOW_BACKEND_SDL
		return backend == WindowBackend::SDL;
#else
		return false;
#endif
	}

	WindowBackendSelection ResolveWindowBackend(
		const std::optional<std::string>& cliValue,
		const std::optional<std::string>& environmentValue)
	{
		WindowBackendSelection selection;
#if PLATFORM_EMSCRIPTEN
		selection.Backend = WindowBackend::SDL;
#endif
		const std::optional<std::string>& requested = cliValue.has_value() ? cliValue : environmentValue;
		if (!requested.has_value())
			return selection;

		selection.Requested = *requested;
		if (*requested == "sfml")
		{
#if PLATFORM_EMSCRIPTEN
			selection.Backend = WindowBackend::SDL;
			selection.Warning = "Window backend 'sfml' is unavailable in the browser; using 'sdl'";
#else
			selection.Backend = WindowBackend::SFML;
#endif
			return selection;
		}
		if (*requested == "sdl")
		{
			if (IsWindowBackendCompiled(WindowBackend::SDL))
			{
				selection.Backend = WindowBackend::SDL;
				return selection;
			}
			selection.Warning = "Window backend 'sdl' is not compiled; falling back to 'sfml'";
			return selection;
		}

		selection.Warning = "Unknown window backend '" + *requested +
#if PLATFORM_EMSCRIPTEN
			"'; falling back to 'sdl'";
#else
			"'; falling back to 'sfml'";
#endif
		return selection;
	}

	std::unique_ptr<PlatformWindow> CreatePlatformWindow(WindowBackend backend)
	{
		if (backend == WindowBackend::SDL)
		{
#if FURY_WINDOW_BACKEND_SDL
			return CreateSDLPlatformWindow();
#else
			return nullptr;
#endif
		}
#if !PLATFORM_EMSCRIPTEN
		return CreateSFMLPlatformWindow();
#else
		return nullptr;
#endif
	}
}
