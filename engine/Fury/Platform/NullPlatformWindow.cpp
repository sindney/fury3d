#include "Fury/Platform/NullPlatformWindow.h"

namespace fury
{
	bool NullPlatformWindow::Create(const WindowCreateDesc& desc)
	{
		Configure(desc);
		m_Open = true;
		return true;
	}

	void NullPlatformWindow::Configure(const WindowCreateDesc& desc)
	{
		m_Configuration = desc;
		m_Size = desc.Size;
		m_DrawableSize = desc.Size;
		if (desc.HasPosition) m_Position = desc.Position;
	}

	WindowCreateDesc NullPlatformWindow::GetConfiguration() const
	{
		return m_Configuration;
	}

	void NullPlatformWindow::Close()
	{
		m_Open = false;
	}

	bool NullPlatformWindow::IsOpen() const
	{
		return m_Open;
	}

	bool NullPlatformWindow::PollEvent(PlatformEvent& event)
	{
		if (m_Events.empty())
			return false;
		event = m_Events.front();
		m_Events.pop_front();
		if (event.Type == PlatformEventType::Resized)
			m_Size = event.Size;
		else if (event.Type == PlatformEventType::FocusGained)
			m_Focused = true;
		else if (event.Type == PlatformEventType::FocusLost)
			m_Focused = false;
		return true;
	}

	WindowSize NullPlatformWindow::GetSize() const
	{
		return m_Size;
	}

	void NullPlatformWindow::SetSize(WindowSize size)
	{
		m_Size = size;
		m_DrawableSize = size;
	}

	PlatformPoint NullPlatformWindow::GetPosition() const
	{
		return m_Position;
	}

	void NullPlatformWindow::SetPosition(PlatformPoint position)
	{
		m_Position = position;
	}

	WindowSize NullPlatformWindow::GetDrawableSize() const
	{
		return m_DrawableSize;
	}

	float NullPlatformWindow::GetDisplayScale() const
	{
		return m_DisplayScale;
	}

	bool NullPlatformWindow::HasFocus() const
	{
		return m_Focused;
	}

	void NullPlatformWindow::SetFramerateLimit(unsigned int limit)
	{
		(void)limit;
	}

	void NullPlatformWindow::SetKeyRepeatEnabled(bool enabled)
	{
		(void)enabled;
	}

	void NullPlatformWindow::SetMouseCursorVisible(bool visible)
	{
		m_CursorVisible = visible;
	}

	void NullPlatformWindow::SetMouseCursorGrabbed(bool grabbed)
	{
		m_CursorGrabbed = grabbed;
	}

	PlatformPoint NullPlatformWindow::GetMousePosition() const
	{
		return m_MousePosition;
	}

	void NullPlatformWindow::SetMouseCursorPosition(PlatformPoint position)
	{
		m_MousePosition = position;
	}

	void NullPlatformWindow::SetTextInputActive(bool active)
	{
		m_TextInputActive = active;
	}

	void NullPlatformWindow::SetClipboardText(const std::string& text)
	{
		m_ClipboardText = text;
	}

	std::string NullPlatformWindow::GetClipboardText() const
	{
		return m_ClipboardText;
	}

	NativeWindowDesc NullPlatformWindow::GetNativeWindowDesc() const
	{
		return {};
	}

	void NullPlatformWindow::PollJoysticks(PlatformJoystickState* states, unsigned int count)
	{
		for (unsigned int i = 0; i < count; ++i)
			states[i] = {};
	}

	PlatformGLContext* NullPlatformWindow::GetGLContext()
	{
		return nullptr;
	}

	const char* NullPlatformWindow::GetBackendName() const
	{
		return "null";
	}

	void NullPlatformWindow::PushEvent(const PlatformEvent& event)
	{
		m_Events.push_back(event);
	}

	void NullPlatformWindow::SetDrawableSize(WindowSize size)
	{
		m_DrawableSize = size;
	}

	void NullPlatformWindow::SetDisplayScale(float scale)
	{
		m_DisplayScale = scale;
	}

	void NullPlatformWindow::SetFocused(bool focused)
	{
		m_Focused = focused;
	}
}
