#ifndef _FURY_NULL_PLATFORM_WINDOW_H_
#define _FURY_NULL_PLATFORM_WINDOW_H_

#include <deque>

#include "Fury/Platform/PlatformWindow.h"

namespace fury
{
	class NullPlatformWindow final : public PlatformWindow
	{
	public:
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

		void PushEvent(const PlatformEvent& event);
		void SetDrawableSize(WindowSize size);
		void SetDisplayScale(float scale);
		void SetFocused(bool focused);

	private:
		bool m_Open = false;
		bool m_Focused = false;
		bool m_CursorVisible = true;
		bool m_CursorGrabbed = false;
		bool m_TextInputActive = false;
		float m_DisplayScale = 1.0f;
		WindowSize m_Size;
		WindowSize m_DrawableSize;
		WindowCreateDesc m_Configuration;
		PlatformPoint m_Position;
		PlatformPoint m_MousePosition;
		std::string m_ClipboardText;
		std::deque<PlatformEvent> m_Events;
	};
}

#endif
