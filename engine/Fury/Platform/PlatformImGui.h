#ifndef _FURY_PLATFORM_IMGUI_H_
#define _FURY_PLATFORM_IMGUI_H_

#include "Fury/Platform/PlatformTypes.h"

namespace fury
{
	class PlatformWindow;

	bool InitializeImGuiPlatform(PlatformWindow* window);
	void ShutdownImGuiPlatform(PlatformWindow* window);
	void NewImGuiPlatformFrame(PlatformWindow* window, float deltaTime);
	void ProcessImGuiPlatformEvent(PlatformWindow* window, const PlatformEvent& event);
}

#endif
