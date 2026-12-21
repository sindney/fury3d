#ifndef _FURY_GAME_UI_H_
#define _FURY_GAME_UI_H_

#include <memory>
#include <string>
#include <vector>

#include "Fury/Macros.h"
#include "Fury/Platform/PlatformTypes.h"

namespace Rml { class Context; class ElementDocument; }

namespace fury
{
	class PlatformWindow;
	class Texture;
	// Game UI (RmlUi) integration: one "main" context, documents loaded
	// through the engine VFS, input forwarded from Engine::HandleEvent,
	// draw data snapshotted into the frame packet (the Gui.cpp pattern).
	// Active in every binary; headless use (fury exec / furye-cli) lazily
	// creates a windowless context so layout and tree queries still work.
	namespace GameUI
	{
		bool FURY_API Initialize(PlatformWindow* window, float dpRatio);

		bool FURY_API EnsureInitialized();

		void FURY_API Shutdown();

		void FURY_API Update(float dt);

		void FURY_API HandleEvent(const PlatformEvent& event);

		FURY_API Rml::Context *GetContext();

		FURY_API Rml::ElementDocument *LoadDocument(const std::string &path);

		FURY_API Rml::ElementDocument *GetDocument(const std::string &path);
		bool FURY_API ShowDocument(const std::string &path);
		bool FURY_API HideDocument(const std::string &path);
		bool FURY_API ToggleDocument(const std::string &path);
		bool FURY_API CloseDocument(const std::string &path);

		bool FURY_API WantCaptureMouse();

		bool FURY_API WantCaptureKeyboard();

		void FURY_API SetDebuggerVisible(bool visible);

		std::shared_ptr<void> FURY_API BuildDrawSnapshot();
		void FURY_API RenderSnapshot(const std::shared_ptr<void> &frame);

		void FURY_API CollectUITextures(std::vector<std::shared_ptr<Texture>> &out);
	}
}

#endif // _FURY_GAME_UI_H_
