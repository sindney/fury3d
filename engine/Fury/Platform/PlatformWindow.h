#ifndef _FURY_PLATFORM_WINDOW_H_
#define _FURY_PLATFORM_WINDOW_H_

#include <memory>
#include <optional>
#include <string>

#include "Fury/Macros.h"
#include "Fury/Platform/PlatformTypes.h"

namespace fury
{
	struct PlatformVersion
	{
		int Major = 0;
		int Minor = 0;
	};

	class FURY_API PlatformGLContext
	{
	public:
		virtual ~PlatformGLContext() = default;

		virtual bool MakeCurrent(bool active) = 0;
		virtual PlatformVersion GetVersion() const = 0;
		virtual void* GetProcAddress(const char* name) const = 0;
		virtual bool SetSwapInterval(int interval) = 0;
		virtual void Present() = 0;
	};

	class FURY_API PlatformWindow
	{
	public:
		virtual ~PlatformWindow() = default;

		virtual bool Create(const WindowCreateDesc& desc) = 0;
		virtual void Configure(const WindowCreateDesc& desc) = 0;
		virtual WindowCreateDesc GetConfiguration() const = 0;
		virtual void Close() = 0;
		virtual bool IsOpen() const = 0;
		virtual bool PollEvent(PlatformEvent& event) = 0;
		virtual WindowSize GetSize() const = 0;
		virtual void SetSize(WindowSize size) = 0;
		virtual PlatformPoint GetPosition() const = 0;
		virtual void SetPosition(PlatformPoint position) = 0;
		virtual WindowSize GetDrawableSize() const = 0;
		virtual float GetDisplayScale() const = 0;
		virtual bool HasFocus() const = 0;
		virtual void SetFramerateLimit(unsigned int limit) = 0;
		virtual void SetKeyRepeatEnabled(bool enabled) = 0;
		virtual void SetMouseCursorVisible(bool visible) = 0;
		virtual void SetMouseCursorGrabbed(bool grabbed) = 0;
		virtual PlatformPoint GetMousePosition() const = 0;
		virtual void SetMouseCursorPosition(PlatformPoint position) = 0;
		virtual void SetTextInputActive(bool active) = 0;
		virtual void SetClipboardText(const std::string& text) = 0;
		virtual std::string GetClipboardText() const = 0;
		virtual NativeWindowDesc GetNativeWindowDesc() const = 0;
		virtual void PollJoysticks(PlatformJoystickState* states, unsigned int count) = 0;
		virtual PlatformGLContext* GetGLContext() = 0;
		virtual const char* GetBackendName() const = 0;
	};

	enum class WindowBackend
	{
		SFML,
		SDL
	};

	struct WindowBackendSelection
	{
		WindowBackend Backend = WindowBackend::SFML;
		std::string Requested;
		std::string Warning;
	};

	FURY_API const char* WindowBackendName(WindowBackend backend);
	FURY_API bool IsWindowBackendCompiled(WindowBackend backend);
	FURY_API WindowBackendSelection ResolveWindowBackend(
		const std::optional<std::string>& cliValue,
		const std::optional<std::string>& environmentValue);
	FURY_API std::unique_ptr<PlatformWindow> CreatePlatformWindow(WindowBackend backend);
}

#endif
