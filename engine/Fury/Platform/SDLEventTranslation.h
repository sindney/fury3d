#ifndef _FURY_SDL_EVENT_TRANSLATION_H_
#define _FURY_SDL_EVENT_TRANSLATION_H_

#include <cstdint>
#include <vector>

#include "Fury/Platform/PlatformTypes.h"

union SDL_Event;

namespace fury
{
	bool TranslateSDLEvent(const SDL_Event& native, unsigned int modifiers,
		std::vector<PlatformEvent>& out);
	bool CanonicalToSDLEvent(const PlatformEvent& event, uint32_t windowId, SDL_Event& out);
}

#endif
