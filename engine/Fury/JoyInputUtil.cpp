#include "Fury/JoyInputUtil.h"

#include "Fury/Platform/PlatformWindow.h"

namespace fury
{
	JoyInputUtil::JoyInputUtil()
	{
		for (unsigned int i = 0; i < MaxJoysticks; i++)
		{
			m_ButtonCounts[i] = 0;
			m_Connected[i] = false;
			for (unsigned int b = 0; b < MaxButtons; b++)
				m_Buttons[i][b] = m_ButtonsPrev[i][b] = false;
			for (unsigned int a = 0; a < MaxAxes; a++)
				m_Axes[i][a] = 0.0f;
		}
	}

	bool JoyInputUtil::IsConnected(unsigned int id) const
	{
		if (id >= MaxJoysticks) return false;
		return m_Connected[id];
	}

	unsigned int JoyInputUtil::GetButtonCount(unsigned int id) const
	{
		if (id >= MaxJoysticks || !m_Connected[id]) return 0;
		return m_ButtonCounts[id];
	}

	bool JoyInputUtil::IsButtonDown(unsigned int id, unsigned int button) const
	{
		if (id >= MaxJoysticks) return false;
		if (button >= MaxButtons) return false;
		return m_Buttons[id][button];
	}

	bool JoyInputUtil::WasButtonPressed(unsigned int id, unsigned int button) const
	{
		if (id >= MaxJoysticks) return false;
		if (button >= MaxButtons) return false;
		return m_Buttons[id][button] && !m_ButtonsPrev[id][button];
	}

	float JoyInputUtil::GetAxis(unsigned int id, unsigned int axis) const
	{
		if (id >= MaxJoysticks) return 0.0f;
		if (axis >= MaxAxes) return 0.0f;
		return m_Axes[id][axis];
	}

	void JoyInputUtil::BindWindow(PlatformWindow* window)
	{
		m_Window = window;
	}

	void JoyInputUtil::PollState()
	{
		PlatformJoystickState states[MaxJoysticks];
		if (m_Window != nullptr)
			m_Window->PollJoysticks(states, MaxJoysticks);

		for (unsigned int i = 0; i < MaxJoysticks; i++)
		{
			const bool connected = m_Window != nullptr && states[i].Connected;
			if (connected != m_Connected[i])
			{
				m_Connected[i] = connected;
				if (connected)
					OnConnected->Emit(std::move(i));
				else
					OnDisconnected->Emit(std::move(i));
			}
			m_ButtonCounts[i] = connected ? states[i].ButtonCount : 0;
			for (unsigned int b = 0; b < MaxButtons; b++)
			{
				m_ButtonsPrev[i][b] = m_Buttons[i][b];
				m_Buttons[i][b] = connected && states[i].Buttons[b];
				if (!connected)
					m_ButtonsPrev[i][b] = false;
			}
			for (unsigned int a = 0; a < MaxAxes; a++)
				m_Axes[i][a] = connected && states[i].AxisPresent[a] ? states[i].Axes[a] : 0.0f;
		}
	}
}
