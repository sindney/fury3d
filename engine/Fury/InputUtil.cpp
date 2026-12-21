#include "Fury/InputUtil.h"

#include "Fury/Platform/PlatformWindow.h"

#if PLATFORM_WINDOWS
#include <windows.h>
#endif

#if PLATFORM_MACOS
namespace fury
{
	void furyMacOSSyncCursor(bool grabbed, bool hidden);
	void furyMacOSPollMouseDelta(float &dx, float &dy);
}
#endif

namespace fury
{
	InputUtil::InputUtil(int winWidth, int winHeight)
		: m_WindowSize(winWidth, winHeight), m_MousePosition(0, 0)
	{
		for (unsigned int i = 0; i < MouseButtonCount; i++)
			m_MouseDown[i] = false;

		for (unsigned int i = 0; i < KeyCount; i++)
			m_KeyDown[i] = false;
	}

	void InputUtil::GetWindowSize(int &width, int &height)
	{
		width = m_WindowSize.first;
		height = m_WindowSize.second;
	}

	std::pair<int, int> InputUtil::GetMousePosition()
	{
		return m_MousePosition;
	}

	void InputUtil::BindWindow(PlatformWindow* window)
	{
		m_Window = window;
		if (m_Window != nullptr)
		{
			m_Window->SetMouseCursorGrabbed(m_CursorGrabbed);
			m_Window->SetMouseCursorVisible(m_CursorVisible);
		}
#if PLATFORM_WINDOWS
		int count = ShowCursor(m_CursorVisible ? TRUE : FALSE);
		if (m_CursorVisible) { while (count < 0) count = ShowCursor(TRUE); }
		else                 { while (count >= 0) count = ShowCursor(FALSE); }
#endif
	}

	bool InputUtil::ApplyKeyEvent(const PlatformEvent& event)
	{
		if (!IsValidKey(event.KeyCode)) return false;
		Key code = event.KeyCode;
		if (event.Type == PlatformEventType::KeyPressed)
		{
			m_KeyDown[static_cast<unsigned int>(code)] = true;
			OnKeyDown->Emit(std::move(code));
			return true;
		}
		if (event.Type == PlatformEventType::KeyReleased)
		{
			m_KeyDown[static_cast<unsigned int>(code)] = false;
			OnKeyUp->Emit(std::move(code));
			return true;
		}
		return false;
	}

	bool InputUtil::ApplyMouseButtonEvent(const PlatformEvent& event)
	{
		if (!IsValidMouseButton(event.Button)) return false;
		MouseButton button = event.Button;
		int x = event.Position.X;
		int y = event.Position.Y;
		if (event.Type == PlatformEventType::MouseButtonPressed)
		{
			m_MouseDown[static_cast<unsigned int>(button)] = true;
			OnMouseDown->Emit(std::move(button), std::move(x), std::move(y));
			return true;
		}
		if (event.Type == PlatformEventType::MouseButtonReleased)
		{
			m_MouseDown[static_cast<unsigned int>(button)] = false;
			OnMouseUp->Emit(std::move(button), std::move(x), std::move(y));
			return true;
		}
		return false;
	}

	bool InputUtil::HandleFocusEvent(const PlatformEvent& event, PlatformWindow& window)
	{
		auto seedCursor = [&]()
		{
			const PlatformPoint pos = window.GetMousePosition();
			ResetTransientInputState();
			m_MousePosition = std::make_pair(pos.X, pos.Y);
			int mx = pos.X;
			int my = pos.Y;
			OnMouseMove->Emit(std::move(mx), std::move(my));
			m_NeedsFocusSeed = false;
		};

		if (event.Type == PlatformEventType::FocusLost)
		{
			m_WindowFocused = false;
			ResetTransientInputState();
			OnWindowFocus->Emit(false);
			m_NeedsFocusSeed = true;
			SyncCursorOS();
			return true;
		}
		if (event.Type == PlatformEventType::FocusGained)
		{
			if (m_NeedsFocusSeed) seedCursor();
			m_WindowFocused = true;
			OnWindowFocus->Emit(true);
			SyncCursorOS();
			return true;
		}
#if PLATFORM_MACOS
		if (event.Type == PlatformEventType::MouseEntered && m_NeedsFocusSeed)
			seedCursor();
#endif
		return false;
	}

	void InputUtil::SetCursorGrabbed(bool grabbed)
	{
		m_CursorGrabbed = grabbed;
#if PLATFORM_MACOS
		SyncCursorOS();
#else
		if (m_Window != nullptr)
			m_Window->SetMouseCursorGrabbed(grabbed);
#endif
	}

	void InputUtil::SyncCursorOS()
	{
#if PLATFORM_MACOS
		furyMacOSSyncCursor(m_CursorGrabbed && m_WindowFocused, m_CursorGrabbed && m_WindowFocused && !m_CursorVisible);
#endif
	}

	bool InputUtil::GetCursorGrabbed() const
	{
		return m_CursorGrabbed;
	}

	void InputUtil::SetCursorVisible(bool visible)
	{
		m_CursorVisible = visible;
#if PLATFORM_MACOS
		SyncCursorOS();
#elif PLATFORM_WINDOWS
		if (m_Window != nullptr)
			m_Window->SetMouseCursorVisible(visible);
		int count = ShowCursor(visible ? TRUE : FALSE);
		if (visible) { while (count < 0) count = ShowCursor(TRUE); }
		else         { while (count >= 0) count = ShowCursor(FALSE); }
#else
		if (m_Window != nullptr)
			m_Window->SetMouseCursorVisible(visible);
#endif
	}

	std::pair<int, int> InputUtil::ConsumeMouseDelta()
	{
		const auto out = m_MouseDeltaAccum;
		m_MouseDeltaAccum = {0, 0};
		return out;
	}

	void InputUtil::AddMouseDelta(int dx, int dy)
	{
		m_MouseDeltaAccum.first  += dx;
		m_MouseDeltaAccum.second += dy;
	}

	bool InputUtil::GetWindowFocused()
	{
		return m_WindowFocused;
	}

	float InputUtil::GetMouseWheel()
	{
		return m_MouseWheel;
	}

	void InputUtil::ClearMouseWheel()
	{
		m_MouseWheel = 0.0f;
	}

	bool InputUtil::GetMouseDown()
	{
		for (unsigned int i = 0; i < MouseButtonCount; i++)
		{
			if (m_MouseDown[i])
				return true;
		}
		return false;
	}

	bool InputUtil::GetMouseDown(MouseButton btn)
	{
		return IsValidMouseButton(btn) && m_MouseDown[static_cast<unsigned int>(btn)];
	}

	bool InputUtil::GetKeyDown(Key key)
	{
		return IsValidKey(key) && m_KeyDown[static_cast<unsigned int>(key)];
	}

	void InputUtil::ResetTransientInputState()
	{
		for (unsigned int i = 0; i < KeyCount; ++i)
			m_KeyDown[i] = false;
		for (unsigned int i = 0; i < MouseButtonCount; ++i)
			m_MouseDown[i] = false;
		m_MouseWheel = 0.0f;
		m_MousePosition = std::make_pair(0, 0);
	}
}
