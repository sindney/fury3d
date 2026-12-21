#ifndef _FURY_SDL_PLATFORM_WINDOW_H_
#define _FURY_SDL_PLATFORM_WINDOW_H_

#include <memory>

#include "Fury/Platform/PlatformWindow.h"

namespace fury
{
	int RunSDLInputSmokeTest();

	class SDLPlatformWindow final : public PlatformWindow
	{
	public:
		SDLPlatformWindow();
		~SDLPlatformWindow() override;

		bool Create(const WindowCreateDesc& desc) override;
		void Configure(const WindowCreateDesc& desc) override;
		WindowCreateDesc GetConfiguration() const override;
		void Close() override;
		bool IsOpen() const override;
		bool PollEvent(PlatformEvent& event) override;
		WindowSize GetSize() const override;
		void SetSize(WindowSize size) override;
		PlatformPoint GetPosition() const override;
		void SetPosition(PlatformPoint position) override;
		WindowSize GetDrawableSize() const override;
		float GetDisplayScale() const override;
		bool HasFocus() const override;
		void SetFramerateLimit(unsigned int limit) override;
		void SetKeyRepeatEnabled(bool enabled) override;
		void SetMouseCursorVisible(bool visible) override;
		void SetMouseCursorGrabbed(bool grabbed) override;
		PlatformPoint GetMousePosition() const override;
		void SetMouseCursorPosition(PlatformPoint position) override;
		void SetTextInputActive(bool active) override;
		void SetClipboardText(const std::string& text) override;
		std::string GetClipboardText() const override;
		NativeWindowDesc GetNativeWindowDesc() const override;
		void PollJoysticks(PlatformJoystickState* states, unsigned int count) override;
		PlatformGLContext* GetGLContext() override;
		const char* GetBackendName() const override;

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;

		friend bool InitializeSDLImGuiPlatform(PlatformWindow* window);
		friend void ShutdownSDLImGuiPlatform(PlatformWindow* window);
		friend void NewSDLImGuiPlatformFrame(PlatformWindow* window, float deltaTime);
		friend void ProcessSDLImGuiPlatformEvent(PlatformWindow* window, const PlatformEvent& event);
	};
}

#endif
