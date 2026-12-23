#include "Fury/Gui.h"

#include <emscripten.h>

namespace fury::Gui
{
	namespace
	{
		PlatformWindow* s_Window = nullptr;
	}

	bool Initialize(PlatformWindow* window, float, float)
	{
		s_Window = window;
		return true;
	}

	void Shutdown() { s_Window = nullptr; }
	void HandleEvent(const PlatformEvent&) {}
	bool HandleConsoleEvent(const PlatformEvent&) { return false; }
	bool ConsoleOpen() { return false; }
	void TickConsole() {}
	void TickDiagnostics() {}
	void NewFrame(float) {}
	void ShowDefault(float) {}
	void Render() {}
	std::shared_ptr<void> BuildDrawDataSnapshot() { return nullptr; }
	void RenderSnapshot(const std::shared_ptr<void>&) {}
	void RetainTextureForNextSnapshot(const std::shared_ptr<Texture>&) {}
	bool WantCaptureMouse() { return false; }
	bool WantCaptureKeyboard() { return false; }
	std::pair<bool, bool> Begin(const char*, bool) { return { false, false }; }
	void End() {}
	float SliderFloat(const char*, float current, float, float) { return current; }
	bool Checkbox(const char*, bool current) { return current; }
	bool Button(const char*) { return false; }
	void Separator() {}
	void Text(const char*) {}
	bool BeginMenu(const char*) { return false; }
	void EndMenu() {}
	bool MenuItem(const char*) { return false; }
	std::string InputText(const char*, const std::string& current, int) { return current; }
	void SetMenuBarCallback(std::function<void()>) {}
	void InvokeMenuBarCallback() {}
	void CloseWindow()
	{
		EM_ASM({ window.Fury.mark('close_requested'); });
		if (s_Window) s_Window->Close();
	}
}
