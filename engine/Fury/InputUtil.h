#ifndef _FURY_INPUT_UTIL_H_
#define _FURY_INPUT_UTIL_H_

#include "Fury/Signal.h"
#include "Fury/Singleton.h"
#include "Fury/EnumUtil.h"
#include "Fury/Platform/PlatformTypes.h"

namespace fury
{
	class PlatformWindow;

	class FURY_API InputUtil final : public Singleton<InputUtil, int, int>
	{
		friend class Engine;

	public:

		typedef std::shared_ptr<InputUtil> Ptr;

	private:

		std::pair<int, int> m_WindowSize;

		std::pair<int, int> m_MousePosition;

		bool m_WindowFocused = false;

		bool m_MouseInWindow = true;

		bool m_NeedsFocusSeed = true;

		float m_MouseWheel = 0.0f;

		bool m_MouseDown[MouseButtonCount];

		bool m_KeyDown[KeyCount];

		PlatformWindow* m_Window = nullptr;

		bool m_CursorGrabbed = false;

		bool m_CursorVisible = true;

		std::pair<int, int> m_MouseDeltaAccum {0, 0};

	public:

		Signal<Key>::Ptr OnKeyDown = Signal<Key>::Create();

		Signal<Key>::Ptr OnKeyUp = Signal<Key>::Create();

		Signal<>::Ptr OnWindowClosed = Signal<>::Create();

		Signal<int, int>::Ptr OnWindowResized = Signal<int, int>::Create();

		Signal<bool>::Ptr OnWindowFocus = Signal<bool>::Create();

		Signal<size_t>::Ptr OnTextEntered = Signal<size_t>::Create();

		Signal<bool>::Ptr OnMouseEnter = Signal<bool>::Create();

		Signal<float, int, int>::Ptr OnMouseWheel = Signal<float, int, int>::Create();

		Signal<int, int>::Ptr OnMouseMove = Signal<int, int>::Create();

		Signal<MouseButton, int, int>::Ptr OnMouseDown = Signal<MouseButton, int, int>::Create();

		Signal<MouseButton, int, int>::Ptr OnMouseUp = Signal<MouseButton, int, int>::Create();

		InputUtil(int winWidth, int winHeight);

		void GetWindowSize(int &width, int &height);

		std::pair<int, int> GetMousePosition();

		void BindWindow(PlatformWindow* window);

		bool ApplyKeyEvent(const PlatformEvent& event);

		bool ApplyMouseButtonEvent(const PlatformEvent& event);

		bool HandleFocusEvent(const PlatformEvent& event, PlatformWindow& window);

		void SetCursorGrabbed(bool grabbed);

		bool GetCursorGrabbed() const;

		void SetCursorVisible(bool visible);

		void SyncCursorOS();

		std::pair<int, int> ConsumeMouseDelta();

		void AddMouseDelta(int dx, int dy);

		bool GetWindowFocused();

		float GetMouseWheel();

		void ClearMouseWheel();

		bool GetMouseDown();

		bool GetMouseDown(MouseButton btn);

		bool GetKeyDown(Key key);

		void ResetTransientInputState();
	};
}

#endif // _FURY_INPUT_UTIL_H_
