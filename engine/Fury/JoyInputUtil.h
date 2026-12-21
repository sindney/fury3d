#ifndef _FURY_JOY_INPUT_UTIL_H_
#define _FURY_JOY_INPUT_UTIL_H_

#include "Fury/Platform/PlatformTypes.h"
#include "Fury/Signal.h"
#include "Fury/Singleton.h"

namespace fury
{
	class PlatformWindow;

	class FURY_API JoyInputUtil final : public Singleton<JoyInputUtil>
	{
		friend class Engine;

	public:

		typedef std::shared_ptr<JoyInputUtil> Ptr;

		static constexpr unsigned int MaxJoysticks = JoystickCount;
		static constexpr unsigned int MaxButtons = JoystickButtonCount;
		static constexpr unsigned int MaxAxes = JoystickAxisCount;

		enum class FURY_API Button : unsigned int {
			A = 0,
			B = 1,
			X = 2,
			Y = 3,
			LB = 4,
			RB = 5,
			BACK = 6,
			START = 7,
			L3 = 8,
			R3 = 9,
		};

		Signal<unsigned int>::Ptr OnConnected = Signal<unsigned int>::Create();
		Signal<unsigned int>::Ptr OnDisconnected = Signal<unsigned int>::Create();

		JoyInputUtil();

		bool IsConnected(unsigned int id) const;
		unsigned int GetButtonCount(unsigned int id) const;
		bool IsButtonDown(unsigned int id, unsigned int button) const;
		bool WasButtonPressed(unsigned int id, unsigned int button) const;
		float GetAxis(unsigned int id, unsigned int axis) const;
		void BindWindow(PlatformWindow* window);
		void PollState();

	private:

		PlatformWindow* m_Window = nullptr;
		unsigned int m_ButtonCounts[MaxJoysticks];
		bool m_Connected[MaxJoysticks];
		bool m_Buttons[MaxJoysticks][MaxButtons];
		bool m_ButtonsPrev[MaxJoysticks][MaxButtons];
		float m_Axes[MaxJoysticks][MaxAxes];
	};
}

#endif // _FURY_JOY_INPUT_UTIL_H_
