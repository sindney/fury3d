#include "Fury/Platform/SFMLPlatformWindow.h"

#include <algorithm>
#include <iostream>

#include <SFML/Window/Clipboard.hpp>
#include <SFML/Window/Context.hpp>
#include <SFML/Window/Event.hpp>
#include <SFML/Window/Joystick.hpp>
#include <SFML/Window/Keyboard.hpp>
#include <SFML/Window/Mouse.hpp>
#include <SFML/Window/VideoMode.hpp>
#include <SFML/Window/Window.hpp>
#include <SFML/Window/WindowBase.hpp>
#include <SFML/System/String.hpp>

#include "Fury/Platform/PlatformImGui.h"
#include "Fury/Platform/BrandIcon.h"
#include "ImGui/backends/imgui_impl_sfml3.h"

#if PLATFORM_MACOS
namespace fury
{
	void* furySFMLGetNativeView(void* window);
}
#endif

namespace fury
{
	namespace
	{
		unsigned int CurrentModifiers()
		{
			unsigned int modifiers = KeyModifierNone;
			if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::LAlt) || sf::Keyboard::isKeyPressed(sf::Keyboard::Key::RAlt))
				modifiers |= KeyModifierAlt;
			if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::LControl) || sf::Keyboard::isKeyPressed(sf::Keyboard::Key::RControl))
				modifiers |= KeyModifierControl;
			if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::LShift) || sf::Keyboard::isKeyPressed(sf::Keyboard::Key::RShift))
				modifiers |= KeyModifierShift;
			if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::LSystem) || sf::Keyboard::isKeyPressed(sf::Keyboard::Key::RSystem))
				modifiers |= KeyModifierSystem;
			return modifiers;
		}

		unsigned int KeyModifiers(bool alt, bool control, bool shift, bool system)
		{
			return (alt ? KeyModifierAlt : 0u) | (control ? KeyModifierControl : 0u)
				| (shift ? KeyModifierShift : 0u) | (system ? KeyModifierSystem : 0u);
		}

		Key ConvertKey(sf::Keyboard::Key key)
		{
			const Key converted = static_cast<Key>(static_cast<int>(key));
			return IsValidKey(converted) ? converted : Key::Unknown;
		}

		MouseButton ConvertButton(sf::Mouse::Button button)
		{
			const MouseButton converted = static_cast<MouseButton>(static_cast<int>(button));
			return IsValidMouseButton(converted) ? converted : MouseButton::Unknown;
		}

		PlatformPoint ConvertPoint(sf::Vector2i point)
		{
			return { point.x, point.y };
		}

		bool ConvertEvent(const sf::Event& native, PlatformEvent& event)
		{
			event = {};
			event.Modifiers = CurrentModifiers();
			if (native.is<sf::Event::Closed>())
				event.Type = PlatformEventType::Closed;
			else if (const auto* resized = native.getIf<sf::Event::Resized>())
			{
				event.Type = PlatformEventType::Resized;
				event.Size = { resized->size.x, resized->size.y };
			}
			else if (native.is<sf::Event::FocusLost>())
				event.Type = PlatformEventType::FocusLost;
			else if (native.is<sf::Event::FocusGained>())
				event.Type = PlatformEventType::FocusGained;
			else if (native.is<sf::Event::MouseEntered>())
				event.Type = PlatformEventType::MouseEntered;
			else if (native.is<sf::Event::MouseLeft>())
				event.Type = PlatformEventType::MouseLeft;
			else if (const auto* key = native.getIf<sf::Event::KeyPressed>())
			{
				event.Type = PlatformEventType::KeyPressed;
				event.KeyCode = ConvertKey(key->code);
				event.Modifiers = KeyModifiers(key->alt, key->control, key->shift, key->system);
			}
			else if (const auto* key = native.getIf<sf::Event::KeyReleased>())
			{
				event.Type = PlatformEventType::KeyReleased;
				event.KeyCode = ConvertKey(key->code);
				event.Modifiers = KeyModifiers(key->alt, key->control, key->shift, key->system);
			}
			else if (const auto* text = native.getIf<sf::Event::TextEntered>())
			{
				event.Type = PlatformEventType::TextEntered;
				event.Unicode = static_cast<uint32_t>(text->unicode);
			}
			else if (const auto* move = native.getIf<sf::Event::MouseMoved>())
			{
				event.Type = PlatformEventType::MouseMoved;
				event.Position = ConvertPoint(move->position);
			}
			else if (const auto* button = native.getIf<sf::Event::MouseButtonPressed>())
			{
				event.Type = PlatformEventType::MouseButtonPressed;
				event.Button = ConvertButton(button->button);
				event.Position = ConvertPoint(button->position);
			}
			else if (const auto* button = native.getIf<sf::Event::MouseButtonReleased>())
			{
				event.Type = PlatformEventType::MouseButtonReleased;
				event.Button = ConvertButton(button->button);
				event.Position = ConvertPoint(button->position);
			}
			else if (const auto* wheel = native.getIf<sf::Event::MouseWheelScrolled>())
			{
				event.Type = PlatformEventType::MouseWheelScrolled;
				event.Position = ConvertPoint(wheel->position);
				event.WheelX = wheel->wheel == sf::Mouse::Wheel::Horizontal ? wheel->delta : 0.0f;
				event.WheelY = wheel->wheel == sf::Mouse::Wheel::Vertical ? wheel->delta : 0.0f;
			}
			else
				return false;
			return true;
		}

		sf::Event ConvertImGuiEvent(const PlatformEvent& event)
		{
			const bool alt = (event.Modifiers & KeyModifierAlt) != 0;
			const bool control = (event.Modifiers & KeyModifierControl) != 0;
			const bool shift = (event.Modifiers & KeyModifierShift) != 0;
			const bool system = (event.Modifiers & KeyModifierSystem) != 0;
			switch (event.Type)
			{
			case PlatformEventType::Closed:
				return sf::Event(sf::Event::Closed{});
			case PlatformEventType::Resized:
				return sf::Event(sf::Event::Resized{ sf::Vector2u(event.Size.Width, event.Size.Height) });
			case PlatformEventType::FocusLost:
				return sf::Event(sf::Event::FocusLost{});
			case PlatformEventType::FocusGained:
				return sf::Event(sf::Event::FocusGained{});
			case PlatformEventType::MouseEntered:
				return sf::Event(sf::Event::MouseEntered{});
			case PlatformEventType::MouseLeft:
				return sf::Event(sf::Event::MouseLeft{});
			case PlatformEventType::KeyPressed:
				return sf::Event(sf::Event::KeyPressed{ static_cast<sf::Keyboard::Key>(event.KeyCode),
					sf::Keyboard::Scancode::Unknown, alt, control, shift, system });
			case PlatformEventType::KeyReleased:
				return sf::Event(sf::Event::KeyReleased{ static_cast<sf::Keyboard::Key>(event.KeyCode),
					sf::Keyboard::Scancode::Unknown, alt, control, shift, system });
			case PlatformEventType::TextEntered:
				return sf::Event(sf::Event::TextEntered{ static_cast<char32_t>(event.Unicode) });
			case PlatformEventType::MouseMoved:
				return sf::Event(sf::Event::MouseMoved{ sf::Vector2i(event.Position.X, event.Position.Y) });
			case PlatformEventType::MouseButtonPressed:
				return sf::Event(sf::Event::MouseButtonPressed{ static_cast<sf::Mouse::Button>(event.Button),
					sf::Vector2i(event.Position.X, event.Position.Y) });
			case PlatformEventType::MouseButtonReleased:
				return sf::Event(sf::Event::MouseButtonReleased{ static_cast<sf::Mouse::Button>(event.Button),
					sf::Vector2i(event.Position.X, event.Position.Y) });
			case PlatformEventType::MouseWheelScrolled:
				if (event.WheelX != 0.0f)
					return sf::Event(sf::Event::MouseWheelScrolled{ sf::Mouse::Wheel::Horizontal, event.WheelX,
						sf::Vector2i(event.Position.X, event.Position.Y) });
				return sf::Event(sf::Event::MouseWheelScrolled{ sf::Mouse::Wheel::Vertical, event.WheelY,
					sf::Vector2i(event.Position.X, event.Position.Y) });
			default:
				return sf::Event(sf::Event::Closed{});
			}
		}
	}

	struct SFMLPlatformWindow::Impl
	{
		class GLContext final : public PlatformGLContext
		{
		public:
			explicit GLContext(Impl* owner) : m_Owner(owner) {}

			bool MakeCurrent(bool active) override
			{
				return m_Owner->GLWindow != nullptr && m_Owner->GLWindow->setActive(active);
			}

			PlatformVersion GetVersion() const override
			{
				if (m_Owner->GLWindow == nullptr) return {};
				const auto& settings = m_Owner->GLWindow->getSettings();
				return { static_cast<int>(settings.majorVersion), static_cast<int>(settings.minorVersion) };
			}

			void* GetProcAddress(const char* name) const override
			{
				return reinterpret_cast<void*>(sf::Context::getFunction(name));
			}

			bool SetSwapInterval(int interval) override
			{
				if (m_Owner->GLWindow == nullptr) return false;
				m_Owner->GLWindow->setVerticalSyncEnabled(interval != 0);
				return true;
			}

			void Present() override
			{
				if (m_Owner->GLWindow != nullptr)
					m_Owner->GLWindow->display();
			}

		private:
			Impl* m_Owner;
		};

		Impl() : Context(this) {}

		sf::WindowBase* Window() const
		{
			return GLWindow != nullptr ? static_cast<sf::WindowBase*>(GLWindow.get()) : BaseWindow.get();
		}

		std::unique_ptr<sf::Window> GLWindow;
		std::unique_ptr<sf::WindowBase> BaseWindow;
		GLContext Context;
		WindowCreateDesc Desc;
	};

	SFMLPlatformWindow::SFMLPlatformWindow() : m_Impl(std::make_unique<Impl>()) {}
	SFMLPlatformWindow::~SFMLPlatformWindow() = default;

	bool SFMLPlatformWindow::Create(const WindowCreateDesc& desc)
	{
		Close();
		m_Impl->GLWindow.reset();
		m_Impl->BaseWindow.reset();
		m_Impl->Desc = desc;

		const sf::VideoMode mode(sf::Vector2u(desc.Size.Width, desc.Size.Height));
		std::uint32_t style = desc.Decorated ? (sf::Style::Titlebar | sf::Style::Close) : sf::Style::None;
		if (desc.Decorated && desc.Resizable) style |= sf::Style::Resize;

		if (desc.GraphicsApi == WindowGraphicsApi::None)
		{
			m_Impl->BaseWindow = std::make_unique<sf::WindowBase>();
			m_Impl->BaseWindow->create(mode, desc.Title, style, sf::State::Windowed);
		}
		else
		{
			static const int attempts[][2] = { { 4, 6 }, { 4, 5 }, { 4, 3 }, { 4, 1 }, { 3, 3 } };
			for (const auto& attempt : attempts)
			{
				sf::ContextSettings settings;
				settings.depthBits = desc.DepthBits;
				settings.stencilBits = desc.StencilBits;
				settings.antiAliasingLevel = desc.AntialiasingLevel;
				settings.majorVersion = attempt[0];
				settings.minorVersion = attempt[1];
				settings.attributeFlags = sf::ContextSettings::Attribute::Core;
				auto window = std::make_unique<sf::Window>();
				window->create(mode, desc.Title, style, sf::State::Windowed, settings);
				if (!window->isOpen()) continue;
				const auto& actual = window->getSettings();
				if (actual.majorVersion > 3 || (actual.majorVersion == 3 && actual.minorVersion >= 3))
				{
					m_Impl->GLWindow = std::move(window);
					std::cout << "fury: GL context " << actual.majorVersion << "." << actual.minorVersion
						<< " (requested " << attempt[0] << "." << attempt[1] << ")\n";
					break;
				}
			}
		}

		sf::WindowBase* window = m_Impl->Window();
		if (window == nullptr || !window->isOpen())
		{
			std::cerr << "fury: sfml window creation failed ("
				<< (desc.GraphicsApi == WindowGraphicsApi::OpenGL ? "opengl" : "none") << ")\n";
			return false;
		}
		window->setVisible(desc.Visible);
		if (desc.HasPosition)
			window->setPosition(sf::Vector2i(desc.Position.X, desc.Position.Y));
		window->setKeyRepeatEnabled(true);
		if (m_Impl->GLWindow != nullptr)
		{
			m_Impl->GLWindow->setVerticalSyncEnabled(false);
			(void)m_Impl->GLWindow->setActive(true);
		}
#if PLATFORM_WINDOWS
		ApplyWin32BrandIcon(static_cast<void*>(window->getNativeHandle()));
#else
		const BrandIconPixels icon = GetBrandIconPixels();
		if (icon.Data != nullptr)
			window->setIcon(sf::Vector2u(icon.Width, icon.Height), icon.Data);
#endif
		ApplyMacOSDockBrandIcon();
		return true;
	}

	void SFMLPlatformWindow::Configure(const WindowCreateDesc& desc)
	{
		m_Impl->Desc = desc;
	}

	WindowCreateDesc SFMLPlatformWindow::GetConfiguration() const
	{
		return m_Impl->Desc;
	}

	void SFMLPlatformWindow::Close()
	{
		if (m_Impl->Window() != nullptr)
			m_Impl->Window()->close();
	}

	bool SFMLPlatformWindow::IsOpen() const
	{
		return m_Impl->Window() != nullptr && m_Impl->Window()->isOpen();
	}

	bool SFMLPlatformWindow::PollEvent(PlatformEvent& event)
	{
		sf::WindowBase* window = m_Impl->Window();
		if (window == nullptr) return false;
		while (const auto native = window->pollEvent())
		{
			if (ConvertEvent(*native, event)) return true;
		}
		return false;
	}

	WindowSize SFMLPlatformWindow::GetSize() const
	{
		if (m_Impl->Window() == nullptr) return m_Impl->Desc.Size;
		const sf::Vector2u size = m_Impl->Window()->getSize();
		return { size.x, size.y };
	}

	void SFMLPlatformWindow::SetSize(WindowSize size)
	{
		if (m_Impl->Window() != nullptr)
			m_Impl->Window()->setSize(sf::Vector2u(size.Width, size.Height));
	}

	PlatformPoint SFMLPlatformWindow::GetPosition() const
	{
		if (m_Impl->Window() == nullptr) return {};
		return ConvertPoint(m_Impl->Window()->getPosition());
	}

	void SFMLPlatformWindow::SetPosition(PlatformPoint position)
	{
		if (m_Impl->Window() != nullptr)
			m_Impl->Window()->setPosition(sf::Vector2i(position.X, position.Y));
	}

	WindowSize SFMLPlatformWindow::GetDrawableSize() const
	{
		return GetSize();
	}

	float SFMLPlatformWindow::GetDisplayScale() const
	{
		return 1.0f;
	}

	bool SFMLPlatformWindow::HasFocus() const
	{
		return m_Impl->Window() != nullptr && m_Impl->Window()->hasFocus();
	}

	void SFMLPlatformWindow::SetFramerateLimit(unsigned int limit)
	{
		if (m_Impl->GLWindow != nullptr)
			m_Impl->GLWindow->setFramerateLimit(limit);
	}

	void SFMLPlatformWindow::SetKeyRepeatEnabled(bool enabled)
	{
		if (m_Impl->Window() != nullptr)
			m_Impl->Window()->setKeyRepeatEnabled(enabled);
	}

	void SFMLPlatformWindow::SetMouseCursorVisible(bool visible)
	{
		if (m_Impl->Window() != nullptr)
			m_Impl->Window()->setMouseCursorVisible(visible);
	}

	void SFMLPlatformWindow::SetMouseCursorGrabbed(bool grabbed)
	{
		if (m_Impl->Window() != nullptr)
			m_Impl->Window()->setMouseCursorGrabbed(grabbed);
	}

	PlatformPoint SFMLPlatformWindow::GetMousePosition() const
	{
		if (m_Impl->Window() == nullptr) return {};
		return ConvertPoint(sf::Mouse::getPosition(*m_Impl->Window()));
	}

	void SFMLPlatformWindow::SetMouseCursorPosition(PlatformPoint position)
	{
		if (m_Impl->Window() != nullptr)
			sf::Mouse::setPosition(sf::Vector2i(position.X, position.Y), *m_Impl->Window());
	}

	void SFMLPlatformWindow::SetTextInputActive(bool active)
	{
		(void)active;
	}

	void SFMLPlatformWindow::SetClipboardText(const std::string& text)
	{
		sf::Clipboard::setString(sf::String::fromUtf8(text.begin(), text.end()));
	}

	std::string SFMLPlatformWindow::GetClipboardText() const
	{
		const auto text = sf::Clipboard::getString().toUtf8();
		return std::string(text.begin(), text.end());
	}

	NativeWindowDesc SFMLPlatformWindow::GetNativeWindowDesc() const
	{
		NativeWindowDesc desc;
		if (m_Impl->Window() == nullptr) return desc;
		const sf::WindowHandle handle = m_Impl->Window()->getNativeHandle();
#if PLATFORM_WINDOWS
		desc.Type = NativeWindowType::Win32;
		desc.Window = reinterpret_cast<uintptr_t>(handle);
#elif PLATFORM_MACOS
		desc.Type = NativeWindowType::Cocoa;
		desc.Window = reinterpret_cast<uintptr_t>(handle);
		desc.View = furySFMLGetNativeView(handle);
#elif defined(SFML_SYSTEM_LINUX)
		desc.Type = NativeWindowType::X11;
		desc.Window = static_cast<uintptr_t>(handle);
#endif
		return desc;
	}

	void SFMLPlatformWindow::PollJoysticks(PlatformJoystickState* states, unsigned int count)
	{
		sf::Joystick::update();
		const unsigned int limit = std::min(count, JoystickCount);
		for (unsigned int i = 0; i < limit; ++i)
		{
			PlatformJoystickState& state = states[i];
			state = {};
			state.Connected = sf::Joystick::isConnected(i);
			if (!state.Connected) continue;
			state.ButtonCount = std::min(sf::Joystick::getButtonCount(i), JoystickButtonCount);
			for (unsigned int b = 0; b < state.ButtonCount; ++b)
				state.Buttons[b] = sf::Joystick::isButtonPressed(i, b);
			for (unsigned int a = 0; a < JoystickAxisCount; ++a)
			{
				const auto axis = static_cast<sf::Joystick::Axis>(a);
				state.AxisPresent[a] = sf::Joystick::hasAxis(i, axis);
				state.Axes[a] = state.AxisPresent[a] ? sf::Joystick::getAxisPosition(i, axis) : 0.0f;
			}
		}
		for (unsigned int i = limit; i < count; ++i)
			states[i] = {};
	}

	PlatformGLContext* SFMLPlatformWindow::GetGLContext()
	{
		return m_Impl->GLWindow != nullptr ? &m_Impl->Context : nullptr;
	}

	const char* SFMLPlatformWindow::GetBackendName() const
	{
		return "sfml";
	}

	std::unique_ptr<PlatformWindow> CreateSFMLPlatformWindow()
	{
		return std::make_unique<SFMLPlatformWindow>();
	}

	bool InitializeSFMLImGuiPlatform(PlatformWindow* window)
	{
		auto* sfml = dynamic_cast<SFMLPlatformWindow*>(window);
		return sfml != nullptr && sfml->m_Impl->Window() != nullptr
			&& ImGui_ImplSFML3_Init(sfml->m_Impl->Window());
	}

	void ShutdownSFMLImGuiPlatform(PlatformWindow* window)
	{
		if (dynamic_cast<SFMLPlatformWindow*>(window) != nullptr)
			ImGui_ImplSFML3_Shutdown();
	}

	void NewSFMLImGuiPlatformFrame(PlatformWindow* window, float deltaTime)
	{
		auto* sfml = dynamic_cast<SFMLPlatformWindow*>(window);
		if (sfml != nullptr && sfml->m_Impl->Window() != nullptr)
			ImGui_ImplSFML3_NewFrame(sfml->m_Impl->Window(), deltaTime);
	}

	void ProcessSFMLImGuiPlatformEvent(PlatformWindow* window, const PlatformEvent& event)
	{
		auto* sfml = dynamic_cast<SFMLPlatformWindow*>(window);
		if (sfml == nullptr || event.Type == PlatformEventType::None) return;
		ImGui_ImplSFML3_ProcessEvent(ConvertImGuiEvent(event));
	}
}
