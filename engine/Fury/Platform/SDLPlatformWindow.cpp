#include "Fury/Platform/SDLPlatformWindow.h"

#include <SDL.h>
#include <SDL_metal.h>
#include <SDL_syswm.h>
#include <SDL_vulkan.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <iostream>
#include <thread>
#include <vector>

#include "Fury/Platform/SDLEventTranslation.h"
#if !PLATFORM_EMSCRIPTEN
#include "Fury/Platform/BrandIcon.h"
#include "ImGui/backends/imgui_impl_sdl2.h"
#endif

namespace fury
{
	namespace
	{
		int s_SDLReferenceCount = 0;
	}

	struct SDLPlatformWindow::Impl
	{
		class GLContext final : public PlatformGLContext
		{
		public:
			explicit GLContext(Impl* owner) : m_Owner(owner) {}

			bool MakeCurrent(bool active) override
			{
				if (m_Owner->Window == nullptr || m_Owner->Context == nullptr) return false;
				return SDL_GL_MakeCurrent(m_Owner->Window, active ? m_Owner->Context : nullptr) == 0;
			}

			PlatformVersion GetVersion() const override
			{
				PlatformVersion version;
				SDL_GL_GetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, &version.Major);
				SDL_GL_GetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, &version.Minor);
				return version;
			}

			void* GetProcAddress(const char* name) const override
			{
				return SDL_GL_GetProcAddress(name);
			}

			bool SetSwapInterval(int interval) override
			{
				return SDL_GL_SetSwapInterval(interval) == 0;
			}

			void Present() override
			{
				if (m_Owner->Window == nullptr) return;
				if (m_Owner->FrameLimit > 0)
				{
					const auto frameDuration = std::chrono::duration<double>(1.0 / m_Owner->FrameLimit);
					const auto target = m_Owner->LastPresent + std::chrono::duration_cast<std::chrono::steady_clock::duration>(frameDuration);
					if (m_Owner->LastPresent.time_since_epoch().count() != 0)
						std::this_thread::sleep_until(target);
				}
				SDL_GL_SwapWindow(m_Owner->Window);
				m_Owner->LastPresent = std::chrono::steady_clock::now();
			}

		private:
			Impl* m_Owner;
		};

		Impl() : GL(this) {}

		bool Initialize()
		{
			if (Initialized) return true;
			SDL_SetMainReady();
			if (SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_JOYSTICK) != 0)
			{
				std::cerr << "fury: SDL initialization failed: " << SDL_GetError() << "\n";
				return false;
			}
			Initialized = true;
			++s_SDLReferenceCount;
			SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
			return true;
		}

		void Shutdown()
		{
			if (!Initialized) return;
			Initialized = false;
			if (--s_SDLReferenceCount == 0)
				SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_JOYSTICK);
		}

		SDL_Window* Window = nullptr;
		SDL_GLContext Context = nullptr;
		GLContext GL;
		WindowCreateDesc Desc;
		std::deque<PlatformEvent> Events;
		SDL_Joystick* Joysticks[JoystickCount] = {};
		SDL_MetalView MetalView = nullptr;
		void* MetalLayer = nullptr;
		bool Initialized = false;
		bool KeyRepeatEnabled = true;
		unsigned int FrameLimit = 0;
		std::chrono::steady_clock::time_point LastPresent;
	};

	SDLPlatformWindow::SDLPlatformWindow() : m_Impl(std::make_unique<Impl>()) {}

	SDLPlatformWindow::~SDLPlatformWindow()
	{
		Close();
		for (unsigned int i = 0; i < JoystickCount; ++i)
		{
			if (m_Impl->Joysticks[i] != nullptr)
				SDL_JoystickClose(m_Impl->Joysticks[i]);
		}
		m_Impl->Shutdown();
	}

	bool SDLPlatformWindow::Create(const WindowCreateDesc& desc)
	{
		Close();
		m_Impl->Desc = desc;
		if (!m_Impl->Initialize()) return false;

		Uint32 flags = 0;
		if (desc.Resizable) flags |= SDL_WINDOW_RESIZABLE;
		if (!desc.Decorated) flags |= SDL_WINDOW_BORDERLESS;
		flags |= desc.Visible ? SDL_WINDOW_SHOWN : SDL_WINDOW_HIDDEN;
		if (desc.GraphicsApi == WindowGraphicsApi::OpenGL)
			flags |= SDL_WINDOW_OPENGL;
		else
		{
#if PLATFORM_EMSCRIPTEN
			// The WebGPU backend owns the canvas surface.
#elif PLATFORM_MACOS
			flags |= SDL_WINDOW_METAL;
#else
			flags |= SDL_WINDOW_VULKAN;
#endif
		}
		const int x = desc.HasPosition ? desc.Position.X : SDL_WINDOWPOS_CENTERED;
		const int y = desc.HasPosition ? desc.Position.Y : SDL_WINDOWPOS_CENTERED;

		if (desc.GraphicsApi == WindowGraphicsApi::None)
		{
			m_Impl->Window = SDL_CreateWindow(desc.Title.c_str(), x, y,
				static_cast<int>(desc.Size.Width), static_cast<int>(desc.Size.Height), flags);
		}
		else
		{
			static const int attempts[][2] = { { 4, 6 }, { 4, 5 }, { 4, 3 }, { 4, 1 }, { 3, 3 } };
			for (const auto& attempt : attempts)
			{
				SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, attempt[0]);
				SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, attempt[1]);
				SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
				SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, static_cast<int>(desc.DepthBits));
				SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, static_cast<int>(desc.StencilBits));
				SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
				SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, desc.AntialiasingLevel > 0 ? 1 : 0);
				SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, static_cast<int>(desc.AntialiasingLevel));
				SDL_Window* window = SDL_CreateWindow(desc.Title.c_str(), x, y,
					static_cast<int>(desc.Size.Width), static_cast<int>(desc.Size.Height), flags);
				if (window == nullptr) continue;
				SDL_GLContext context = SDL_GL_CreateContext(window);
				if (context == nullptr)
				{
					SDL_DestroyWindow(window);
					continue;
				}
				int major = 0, minor = 0;
				SDL_GL_GetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, &major);
				SDL_GL_GetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, &minor);
				if (major > 3 || (major == 3 && minor >= 3))
				{
					m_Impl->Window = window;
					m_Impl->Context = context;
					std::cout << "fury: GL context " << major << "." << minor
						<< " (requested " << attempt[0] << "." << attempt[1] << ")\n";
					break;
				}
				SDL_GL_DeleteContext(context);
				SDL_DestroyWindow(window);
			}
		}

		if (m_Impl->Window == nullptr)
		{
			std::cerr << "fury: sdl window creation failed ("
				<< (desc.GraphicsApi == WindowGraphicsApi::OpenGL ? "opengl" : "none")
				<< "): " << SDL_GetError() << "\n";
			return false;
		}
		if (m_Impl->Context != nullptr)
		{
			(void)SDL_GL_MakeCurrent(m_Impl->Window, m_Impl->Context);
			(void)SDL_GL_SetSwapInterval(0);
		}
		SDL_StartTextInput();
#if !PLATFORM_EMSCRIPTEN
#if PLATFORM_WINDOWS
		SDL_SysWMinfo wmInfo;
		SDL_VERSION(&wmInfo.version);
		if (SDL_GetWindowWMInfo(m_Impl->Window, &wmInfo) == SDL_TRUE)
			ApplyWin32BrandIcon(wmInfo.info.win.window);
#else
		const BrandIconPixels icon = GetBrandIconPixels();
		if (icon.Data != nullptr)
		{
			SDL_Surface* surface = SDL_CreateRGBSurfaceFrom(const_cast<unsigned char*>(icon.Data),
				static_cast<int>(icon.Width), static_cast<int>(icon.Height), 32,
				static_cast<int>(icon.Width * 4), 0x000000ffu, 0x0000ff00u, 0x00ff0000u, 0xff000000u);
			if (surface != nullptr)
			{
				SDL_SetWindowIcon(m_Impl->Window, surface);
				SDL_FreeSurface(surface);
			}
		}
#endif
		ApplyMacOSDockBrandIcon();
#endif
		return true;
	}

	void SDLPlatformWindow::Configure(const WindowCreateDesc& desc)
	{
		m_Impl->Desc = desc;
	}

	WindowCreateDesc SDLPlatformWindow::GetConfiguration() const
	{
		return m_Impl->Desc;
	}

	void SDLPlatformWindow::Close()
	{
		m_Impl->Events.clear();
		if (m_Impl->MetalView != nullptr)
		{
			SDL_Metal_DestroyView(m_Impl->MetalView);
			m_Impl->MetalView = nullptr;
			m_Impl->MetalLayer = nullptr;
		}
		if (m_Impl->Context != nullptr)
		{
			SDL_GL_DeleteContext(m_Impl->Context);
			m_Impl->Context = nullptr;
		}
		if (m_Impl->Window != nullptr)
		{
			SDL_DestroyWindow(m_Impl->Window);
			m_Impl->Window = nullptr;
		}
	}

	bool SDLPlatformWindow::IsOpen() const
	{
		return m_Impl->Window != nullptr;
	}

	bool SDLPlatformWindow::PollEvent(PlatformEvent& event)
	{
		if (m_Impl->Events.empty() && m_Impl->Window != nullptr)
		{
			SDL_Event native;
			while (SDL_PollEvent(&native))
			{
				std::vector<PlatformEvent> translated;
				if (!TranslateSDLEvent(native, static_cast<unsigned int>(SDL_GetModState()), translated))
					continue;
				for (PlatformEvent& item : translated)
				{
					if (item.Type == PlatformEventType::KeyPressed && item.Repeat && !m_Impl->KeyRepeatEnabled)
						continue;
					if (item.Type == PlatformEventType::Resized && item.Size.Width == 0)
						item.Size = GetSize();
					m_Impl->Events.push_back(item);
				}
			}
		}
		if (m_Impl->Events.empty()) return false;
		event = m_Impl->Events.front();
		m_Impl->Events.pop_front();
		return true;
	}

	WindowSize SDLPlatformWindow::GetSize() const
	{
		if (m_Impl->Window == nullptr) return m_Impl->Desc.Size;
		int width = 0, height = 0;
		SDL_GetWindowSize(m_Impl->Window, &width, &height);
		return { static_cast<unsigned int>(width), static_cast<unsigned int>(height) };
	}

	void SDLPlatformWindow::SetSize(WindowSize size)
	{
		if (m_Impl->Window != nullptr)
			SDL_SetWindowSize(m_Impl->Window, static_cast<int>(size.Width), static_cast<int>(size.Height));
	}

	PlatformPoint SDLPlatformWindow::GetPosition() const
	{
		if (m_Impl->Window == nullptr) return m_Impl->Desc.Position;
		PlatformPoint position;
		SDL_GetWindowPosition(m_Impl->Window, &position.X, &position.Y);
		return position;
	}

	void SDLPlatformWindow::SetPosition(PlatformPoint position)
	{
		if (m_Impl->Window != nullptr)
			SDL_SetWindowPosition(m_Impl->Window, position.X, position.Y);
	}

	WindowSize SDLPlatformWindow::GetDrawableSize() const
	{
		if (m_Impl->Window == nullptr) return GetSize();
		int width = 0, height = 0;
		if (m_Impl->Context != nullptr)
			SDL_GL_GetDrawableSize(m_Impl->Window, &width, &height);
		else
		{
#if PLATFORM_EMSCRIPTEN
			SDL_GL_GetDrawableSize(m_Impl->Window, &width, &height);
#else
			SDL_Vulkan_GetDrawableSize(m_Impl->Window, &width, &height);
#endif
		}
		return { static_cast<unsigned int>(width), static_cast<unsigned int>(height) };
	}

	float SDLPlatformWindow::GetDisplayScale() const
	{
		const WindowSize logical = GetSize();
		const WindowSize drawable = GetDrawableSize();
		if (logical.Width == 0 || logical.Height == 0) return 1.0f;
		const float scale = static_cast<float>(drawable.Width) / static_cast<float>(logical.Width);
		return scale > 0.0f ? scale : 1.0f;
	}

	bool SDLPlatformWindow::HasFocus() const
	{
		return m_Impl->Window != nullptr && (SDL_GetWindowFlags(m_Impl->Window) & SDL_WINDOW_INPUT_FOCUS) != 0;
	}

	void SDLPlatformWindow::SetFramerateLimit(unsigned int limit)
	{
		m_Impl->FrameLimit = limit;
	}

	void SDLPlatformWindow::SetKeyRepeatEnabled(bool enabled)
	{
		m_Impl->KeyRepeatEnabled = enabled;
	}

	void SDLPlatformWindow::SetMouseCursorVisible(bool visible)
	{
		(void)SDL_ShowCursor(visible ? SDL_ENABLE : SDL_DISABLE);
	}

	void SDLPlatformWindow::SetMouseCursorGrabbed(bool grabbed)
	{
		if (m_Impl->Window != nullptr)
			SDL_SetWindowGrab(m_Impl->Window, grabbed ? SDL_TRUE : SDL_FALSE);
	}

	PlatformPoint SDLPlatformWindow::GetMousePosition() const
	{
		PlatformPoint position;
		SDL_GetMouseState(&position.X, &position.Y);
		return position;
	}

	void SDLPlatformWindow::SetMouseCursorPosition(PlatformPoint position)
	{
		if (m_Impl->Window != nullptr)
			SDL_WarpMouseInWindow(m_Impl->Window, position.X, position.Y);
	}

	void SDLPlatformWindow::SetTextInputActive(bool active)
	{
		if (active) SDL_StartTextInput();
		else SDL_StopTextInput();
	}

	void SDLPlatformWindow::SetClipboardText(const std::string& text)
	{
		(void)SDL_SetClipboardText(text.c_str());
	}

	std::string SDLPlatformWindow::GetClipboardText() const
	{
		char* text = SDL_GetClipboardText();
		if (text == nullptr) return {};
		std::string result(text);
		SDL_free(text);
		return result;
	}

	NativeWindowDesc SDLPlatformWindow::GetNativeWindowDesc() const
	{
		NativeWindowDesc desc;
		if (m_Impl->Window == nullptr) return desc;
		SDL_SysWMinfo info;
		SDL_VERSION(&info.version);
		if (!SDL_GetWindowWMInfo(m_Impl->Window, &info)) return desc;
#if PLATFORM_WINDOWS
		desc.Type = NativeWindowType::Win32;
		desc.Window = reinterpret_cast<uintptr_t>(info.info.win.window);
		desc.Instance = info.info.win.hinstance;
#elif PLATFORM_MACOS
		desc.Type = NativeWindowType::Cocoa;
		desc.Window = reinterpret_cast<uintptr_t>(info.info.cocoa.window);
		if (m_Impl->Context == nullptr && m_Impl->MetalView == nullptr)
		{
			m_Impl->MetalView = SDL_Metal_CreateView(m_Impl->Window);
			if (m_Impl->MetalView != nullptr)
				m_Impl->MetalLayer = SDL_Metal_GetLayer(m_Impl->MetalView);
		}
		desc.View = m_Impl->MetalView;
		desc.Layer = m_Impl->MetalLayer;
#elif PLATFORM_LINUX
		desc.Type = NativeWindowType::X11;
		desc.Window = static_cast<uintptr_t>(info.info.x11.window);
		desc.Display = info.info.x11.display;
#endif
		return desc;
	}

	void SDLPlatformWindow::PollJoysticks(PlatformJoystickState* states, unsigned int count)
	{
		SDL_JoystickUpdate();
		const int connectedCount = SDL_NumJoysticks();
		const unsigned int limit = std::min(count, JoystickCount);
		for (unsigned int i = 0; i < limit; ++i)
		{
			PlatformJoystickState& state = states[i];
			state = {};
			if (static_cast<int>(i) >= connectedCount) continue;
			if (m_Impl->Joysticks[i] == nullptr)
				m_Impl->Joysticks[i] = SDL_JoystickOpen(static_cast<int>(i));
			SDL_Joystick* joystick = m_Impl->Joysticks[i];
			if (joystick != nullptr && !SDL_JoystickGetAttached(joystick))
			{
				SDL_JoystickClose(joystick);
				m_Impl->Joysticks[i] = nullptr;
				joystick = nullptr;
			}
			if (joystick == nullptr) continue;
			state.Connected = true;
			const int buttonCount = SDL_JoystickNumButtons(joystick);
			state.ButtonCount = buttonCount > 0 ? std::min(static_cast<unsigned int>(buttonCount), JoystickButtonCount) : 0;
			for (unsigned int b = 0; b < state.ButtonCount; ++b)
				state.Buttons[b] = SDL_JoystickGetButton(joystick, b) != 0;
			const int axisCount = SDL_JoystickNumAxes(joystick);
			const unsigned int axes = axisCount > 0 ? std::min(static_cast<unsigned int>(axisCount), 6u) : 0;
			for (unsigned int a = 0; a < axes; ++a)
			{
				state.AxisPresent[a] = true;
				state.Axes[a] = std::clamp(static_cast<float>(SDL_JoystickGetAxis(joystick, a)) / 327.67f, -100.0f, 100.0f);
			}
			if (SDL_JoystickNumHats(joystick) > 0)
			{
				const Uint8 hat = SDL_JoystickGetHat(joystick, 0);
				state.AxisPresent[6] = state.AxisPresent[7] = true;
				state.Axes[6] = (hat & SDL_HAT_LEFT) ? -100.0f : (hat & SDL_HAT_RIGHT) ? 100.0f : 0.0f;
				state.Axes[7] = (hat & SDL_HAT_DOWN) ? -100.0f : (hat & SDL_HAT_UP) ? 100.0f : 0.0f;
			}
		}
		for (unsigned int i = limit; i < count; ++i)
			states[i] = {};
	}

	PlatformGLContext* SDLPlatformWindow::GetGLContext()
	{
		return m_Impl->Context != nullptr ? &m_Impl->GL : nullptr;
	}

	const char* SDLPlatformWindow::GetBackendName() const
	{
		return "sdl";
	}

	std::unique_ptr<PlatformWindow> CreateSDLPlatformWindow()
	{
		return std::make_unique<SDLPlatformWindow>();
	}

#if !PLATFORM_EMSCRIPTEN
	bool InitializeSDLImGuiPlatform(PlatformWindow* window)
	{
		auto* sdl = dynamic_cast<SDLPlatformWindow*>(window);
		if (sdl == nullptr || sdl->m_Impl->Window == nullptr) return false;
		if (sdl->m_Impl->Context != nullptr)
			return ImGui_ImplSDL2_InitForOpenGL(sdl->m_Impl->Window, sdl->m_Impl->Context);
#if PLATFORM_MACOS
		return ImGui_ImplSDL2_InitForMetal(sdl->m_Impl->Window);
#else
		return ImGui_ImplSDL2_InitForVulkan(sdl->m_Impl->Window);
#endif
	}

	void ShutdownSDLImGuiPlatform(PlatformWindow* window)
	{
		if (dynamic_cast<SDLPlatformWindow*>(window) != nullptr)
		{
			ImGui::DestroyPlatformWindows();
			ImGui_ImplSDL2_Shutdown();
		}
	}

	void NewSDLImGuiPlatformFrame(PlatformWindow* window, float deltaTime)
	{
		(void)deltaTime;
		if (dynamic_cast<SDLPlatformWindow*>(window) != nullptr)
			ImGui_ImplSDL2_NewFrame();
	}

	void ProcessSDLImGuiPlatformEvent(PlatformWindow* window, const PlatformEvent& event)
	{
		auto* sdl = dynamic_cast<SDLPlatformWindow*>(window);
		if (sdl == nullptr || sdl->m_Impl->Window == nullptr) return;
		SDL_Event native;
		if (CanonicalToSDLEvent(event, SDL_GetWindowID(sdl->m_Impl->Window), native))
			(void)ImGui_ImplSDL2_ProcessEvent(&native);
	}
#else
	bool InitializeSDLImGuiPlatform(PlatformWindow*) { return false; }
	void ShutdownSDLImGuiPlatform(PlatformWindow*) {}
	void NewSDLImGuiPlatformFrame(PlatformWindow*, float) {}
	void ProcessSDLImGuiPlatformEvent(PlatformWindow*, const PlatformEvent&) {}
#endif
}
