#include "Fury/Platform/SDLEventTranslation.h"

#include <SDL.h>

#include <cstring>

namespace fury
{
	namespace
	{
		unsigned int ConvertModifiers(unsigned int modifiers)
		{
			unsigned int result = KeyModifierNone;
			if ((modifiers & KMOD_ALT) != 0) result |= KeyModifierAlt;
			if ((modifiers & KMOD_CTRL) != 0) result |= KeyModifierControl;
			if ((modifiers & KMOD_SHIFT) != 0) result |= KeyModifierShift;
			if ((modifiers & KMOD_GUI) != 0) result |= KeyModifierSystem;
			return result;
		}

		unsigned int ConvertModifiersToSDL(unsigned int modifiers)
		{
			unsigned int result = KMOD_NONE;
			if ((modifiers & KeyModifierAlt) != 0) result |= KMOD_ALT;
			if ((modifiers & KeyModifierControl) != 0) result |= KMOD_CTRL;
			if ((modifiers & KeyModifierShift) != 0) result |= KMOD_SHIFT;
			if ((modifiers & KeyModifierSystem) != 0) result |= KMOD_GUI;
			return result;
		}

		Key ConvertKey(SDL_Keycode key)
		{
			switch (key)
			{
			case SDLK_a: return Key::A;
			case SDLK_b: return Key::B;
			case SDLK_c: return Key::C;
			case SDLK_d: return Key::D;
			case SDLK_e: return Key::E;
			case SDLK_f: return Key::F;
			case SDLK_g: return Key::G;
			case SDLK_h: return Key::H;
			case SDLK_i: return Key::I;
			case SDLK_j: return Key::J;
			case SDLK_k: return Key::K;
			case SDLK_l: return Key::L;
			case SDLK_m: return Key::M;
			case SDLK_n: return Key::N;
			case SDLK_o: return Key::O;
			case SDLK_p: return Key::P;
			case SDLK_q: return Key::Q;
			case SDLK_r: return Key::R;
			case SDLK_s: return Key::S;
			case SDLK_t: return Key::T;
			case SDLK_u: return Key::U;
			case SDLK_v: return Key::V;
			case SDLK_w: return Key::W;
			case SDLK_x: return Key::X;
			case SDLK_y: return Key::Y;
			case SDLK_z: return Key::Z;
			case SDLK_0: return Key::Num0;
			case SDLK_1: return Key::Num1;
			case SDLK_2: return Key::Num2;
			case SDLK_3: return Key::Num3;
			case SDLK_4: return Key::Num4;
			case SDLK_5: return Key::Num5;
			case SDLK_6: return Key::Num6;
			case SDLK_7: return Key::Num7;
			case SDLK_8: return Key::Num8;
			case SDLK_9: return Key::Num9;
			case SDLK_ESCAPE: return Key::Escape;
			case SDLK_LCTRL: return Key::LControl;
			case SDLK_LSHIFT: return Key::LShift;
			case SDLK_LALT: return Key::LAlt;
			case SDLK_LGUI: return Key::LSystem;
			case SDLK_RCTRL: return Key::RControl;
			case SDLK_RSHIFT: return Key::RShift;
			case SDLK_RALT: return Key::RAlt;
			case SDLK_RGUI: return Key::RSystem;
			case SDLK_MENU: return Key::Menu;
			case SDLK_LEFTBRACKET: return Key::LBracket;
			case SDLK_RIGHTBRACKET: return Key::RBracket;
			case SDLK_SEMICOLON: return Key::Semicolon;
			case SDLK_COMMA: return Key::Comma;
			case SDLK_PERIOD: return Key::Period;
			case SDLK_QUOTE: return Key::Apostrophe;
			case SDLK_SLASH: return Key::Slash;
			case SDLK_BACKSLASH: return Key::Backslash;
			case SDLK_BACKQUOTE: return Key::Grave;
			case SDLK_EQUALS: return Key::Equal;
			case SDLK_MINUS: return Key::Hyphen;
			case SDLK_SPACE: return Key::Space;
			case SDLK_RETURN:
			case SDLK_KP_ENTER: return Key::Enter;
			case SDLK_BACKSPACE: return Key::Backspace;
			case SDLK_TAB: return Key::Tab;
			case SDLK_PAGEUP: return Key::PageUp;
			case SDLK_PAGEDOWN: return Key::PageDown;
			case SDLK_END: return Key::End;
			case SDLK_HOME: return Key::Home;
			case SDLK_INSERT: return Key::Insert;
			case SDLK_DELETE: return Key::Delete;
			case SDLK_KP_PLUS: return Key::Add;
			case SDLK_KP_MINUS: return Key::Subtract;
			case SDLK_KP_MULTIPLY: return Key::Multiply;
			case SDLK_KP_DIVIDE: return Key::Divide;
			case SDLK_LEFT: return Key::Left;
			case SDLK_RIGHT: return Key::Right;
			case SDLK_UP: return Key::Up;
			case SDLK_DOWN: return Key::Down;
			case SDLK_KP_0: return Key::Numpad0;
			case SDLK_KP_1: return Key::Numpad1;
			case SDLK_KP_2: return Key::Numpad2;
			case SDLK_KP_3: return Key::Numpad3;
			case SDLK_KP_4: return Key::Numpad4;
			case SDLK_KP_5: return Key::Numpad5;
			case SDLK_KP_6: return Key::Numpad6;
			case SDLK_KP_7: return Key::Numpad7;
			case SDLK_KP_8: return Key::Numpad8;
			case SDLK_KP_9: return Key::Numpad9;
			case SDLK_F1: return Key::F1;
			case SDLK_F2: return Key::F2;
			case SDLK_F3: return Key::F3;
			case SDLK_F4: return Key::F4;
			case SDLK_F5: return Key::F5;
			case SDLK_F6: return Key::F6;
			case SDLK_F7: return Key::F7;
			case SDLK_F8: return Key::F8;
			case SDLK_F9: return Key::F9;
			case SDLK_F10: return Key::F10;
			case SDLK_F11: return Key::F11;
			case SDLK_F12: return Key::F12;
			case SDLK_F13: return Key::F13;
			case SDLK_F14: return Key::F14;
			case SDLK_F15: return Key::F15;
			case SDLK_PAUSE: return Key::Pause;
			default: return Key::Unknown;
			}
		}

		SDL_Keycode ConvertKeyToSDL(Key key)
		{
			switch (key)
			{
			case Key::A: return SDLK_a;
			case Key::B: return SDLK_b;
			case Key::C: return SDLK_c;
			case Key::D: return SDLK_d;
			case Key::E: return SDLK_e;
			case Key::F: return SDLK_f;
			case Key::G: return SDLK_g;
			case Key::H: return SDLK_h;
			case Key::I: return SDLK_i;
			case Key::J: return SDLK_j;
			case Key::K: return SDLK_k;
			case Key::L: return SDLK_l;
			case Key::M: return SDLK_m;
			case Key::N: return SDLK_n;
			case Key::O: return SDLK_o;
			case Key::P: return SDLK_p;
			case Key::Q: return SDLK_q;
			case Key::R: return SDLK_r;
			case Key::S: return SDLK_s;
			case Key::T: return SDLK_t;
			case Key::U: return SDLK_u;
			case Key::V: return SDLK_v;
			case Key::W: return SDLK_w;
			case Key::X: return SDLK_x;
			case Key::Y: return SDLK_y;
			case Key::Z: return SDLK_z;
			case Key::Num0: return SDLK_0;
			case Key::Num1: return SDLK_1;
			case Key::Num2: return SDLK_2;
			case Key::Num3: return SDLK_3;
			case Key::Num4: return SDLK_4;
			case Key::Num5: return SDLK_5;
			case Key::Num6: return SDLK_6;
			case Key::Num7: return SDLK_7;
			case Key::Num8: return SDLK_8;
			case Key::Num9: return SDLK_9;
			case Key::Escape: return SDLK_ESCAPE;
			case Key::LControl: return SDLK_LCTRL;
			case Key::LShift: return SDLK_LSHIFT;
			case Key::LAlt: return SDLK_LALT;
			case Key::LSystem: return SDLK_LGUI;
			case Key::RControl: return SDLK_RCTRL;
			case Key::RShift: return SDLK_RSHIFT;
			case Key::RAlt: return SDLK_RALT;
			case Key::RSystem: return SDLK_RGUI;
			case Key::Menu: return SDLK_MENU;
			case Key::LBracket: return SDLK_LEFTBRACKET;
			case Key::RBracket: return SDLK_RIGHTBRACKET;
			case Key::Semicolon: return SDLK_SEMICOLON;
			case Key::Comma: return SDLK_COMMA;
			case Key::Period: return SDLK_PERIOD;
			case Key::Apostrophe: return SDLK_QUOTE;
			case Key::Slash: return SDLK_SLASH;
			case Key::Backslash: return SDLK_BACKSLASH;
			case Key::Grave: return SDLK_BACKQUOTE;
			case Key::Equal: return SDLK_EQUALS;
			case Key::Hyphen: return SDLK_MINUS;
			case Key::Space: return SDLK_SPACE;
			case Key::Enter: return SDLK_RETURN;
			case Key::Backspace: return SDLK_BACKSPACE;
			case Key::Tab: return SDLK_TAB;
			case Key::PageUp: return SDLK_PAGEUP;
			case Key::PageDown: return SDLK_PAGEDOWN;
			case Key::End: return SDLK_END;
			case Key::Home: return SDLK_HOME;
			case Key::Insert: return SDLK_INSERT;
			case Key::Delete: return SDLK_DELETE;
			case Key::Add: return SDLK_KP_PLUS;
			case Key::Subtract: return SDLK_KP_MINUS;
			case Key::Multiply: return SDLK_KP_MULTIPLY;
			case Key::Divide: return SDLK_KP_DIVIDE;
			case Key::Left: return SDLK_LEFT;
			case Key::Right: return SDLK_RIGHT;
			case Key::Up: return SDLK_UP;
			case Key::Down: return SDLK_DOWN;
			case Key::Numpad0: return SDLK_KP_0;
			case Key::Numpad1: return SDLK_KP_1;
			case Key::Numpad2: return SDLK_KP_2;
			case Key::Numpad3: return SDLK_KP_3;
			case Key::Numpad4: return SDLK_KP_4;
			case Key::Numpad5: return SDLK_KP_5;
			case Key::Numpad6: return SDLK_KP_6;
			case Key::Numpad7: return SDLK_KP_7;
			case Key::Numpad8: return SDLK_KP_8;
			case Key::Numpad9: return SDLK_KP_9;
			case Key::F1: return SDLK_F1;
			case Key::F2: return SDLK_F2;
			case Key::F3: return SDLK_F3;
			case Key::F4: return SDLK_F4;
			case Key::F5: return SDLK_F5;
			case Key::F6: return SDLK_F6;
			case Key::F7: return SDLK_F7;
			case Key::F8: return SDLK_F8;
			case Key::F9: return SDLK_F9;
			case Key::F10: return SDLK_F10;
			case Key::F11: return SDLK_F11;
			case Key::F12: return SDLK_F12;
			case Key::F13: return SDLK_F13;
			case Key::F14: return SDLK_F14;
			case Key::F15: return SDLK_F15;
			case Key::Pause: return SDLK_PAUSE;
			default: return SDLK_UNKNOWN;
			}
		}

		MouseButton ConvertButton(unsigned int button)
		{
			switch (button)
			{
			case SDL_BUTTON_LEFT: return MouseButton::Left;
			case SDL_BUTTON_RIGHT: return MouseButton::Right;
			case SDL_BUTTON_MIDDLE: return MouseButton::Middle;
			case SDL_BUTTON_X1: return MouseButton::Extra1;
			case SDL_BUTTON_X2: return MouseButton::Extra2;
			default: return MouseButton::Unknown;
			}
		}

		unsigned int ConvertButtonToSDL(MouseButton button)
		{
			switch (button)
			{
			case MouseButton::Left: return SDL_BUTTON_LEFT;
			case MouseButton::Right: return SDL_BUTTON_RIGHT;
			case MouseButton::Middle: return SDL_BUTTON_MIDDLE;
			case MouseButton::Extra1: return SDL_BUTTON_X1;
			case MouseButton::Extra2: return SDL_BUTTON_X2;
			default: return 0;
			}
		}

		bool NextUTF8(const char*& cursor, uint32_t& codepoint)
		{
			const unsigned char* text = reinterpret_cast<const unsigned char*>(cursor);
			if (text[0] == 0) return false;
			if (text[0] < 0x80)
			{
				codepoint = text[0];
				++cursor;
				return true;
			}
			unsigned int count = 0;
			uint32_t value = 0;
			uint32_t minimum = 0;
			if ((text[0] & 0xe0) == 0xc0) { count = 2; value = text[0] & 0x1f; minimum = 0x80; }
			else if ((text[0] & 0xf0) == 0xe0) { count = 3; value = text[0] & 0x0f; minimum = 0x800; }
			else if ((text[0] & 0xf8) == 0xf0) { count = 4; value = text[0] & 0x07; minimum = 0x10000; }
			else { ++cursor; return NextUTF8(cursor, codepoint); }
			for (unsigned int i = 1; i < count; ++i)
			{
				if (text[i] == 0 || (text[i] & 0xc0) != 0x80)
				{
					++cursor;
					return NextUTF8(cursor, codepoint);
				}
				value = (value << 6) | (text[i] & 0x3f);
			}
			if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
			{
				++cursor;
				return NextUTF8(cursor, codepoint);
			}
			codepoint = value;
			cursor += count;
			return true;
		}

		std::string EncodeUTF8(uint32_t codepoint)
		{
			std::string result;
			if (codepoint <= 0x7f)
				result.push_back(static_cast<char>(codepoint));
			else if (codepoint <= 0x7ff)
			{
				result.push_back(static_cast<char>(0xc0 | (codepoint >> 6)));
				result.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
			}
			else if (codepoint <= 0xffff)
			{
				result.push_back(static_cast<char>(0xe0 | (codepoint >> 12)));
				result.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
				result.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
			}
			else
			{
				result.push_back(static_cast<char>(0xf0 | (codepoint >> 18)));
				result.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f)));
				result.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
				result.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
			}
			return result;
		}
	}

	bool TranslateSDLEvent(const SDL_Event& native, unsigned int modifiers,
		std::vector<PlatformEvent>& out)
	{
		PlatformEvent event;
		event.Modifiers = ConvertModifiers(modifiers);
		switch (native.type)
		{
		case SDL_QUIT:
			event.Type = PlatformEventType::Closed;
			break;
		case SDL_WINDOWEVENT:
			switch (native.window.event)
			{
			case SDL_WINDOWEVENT_CLOSE: event.Type = PlatformEventType::Closed; break;
			case SDL_WINDOWEVENT_RESIZED:
			case SDL_WINDOWEVENT_SIZE_CHANGED:
			case SDL_WINDOWEVENT_DISPLAY_CHANGED:
				event.Type = PlatformEventType::Resized;
				event.Size = { static_cast<unsigned int>(native.window.data1), static_cast<unsigned int>(native.window.data2) };
				if (native.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED) event.Size = {};
				break;
			case SDL_WINDOWEVENT_FOCUS_GAINED: event.Type = PlatformEventType::FocusGained; break;
			case SDL_WINDOWEVENT_FOCUS_LOST: event.Type = PlatformEventType::FocusLost; break;
			case SDL_WINDOWEVENT_ENTER: event.Type = PlatformEventType::MouseEntered; break;
			case SDL_WINDOWEVENT_LEAVE: event.Type = PlatformEventType::MouseLeft; break;
			default: return false;
			}
			break;
		case SDL_KEYDOWN:
		case SDL_KEYUP:
			event.Type = native.type == SDL_KEYDOWN ? PlatformEventType::KeyPressed : PlatformEventType::KeyReleased;
			event.KeyCode = ConvertKey(native.key.keysym.sym);
			event.Modifiers = ConvertModifiers(native.key.keysym.mod);
			event.Repeat = native.key.repeat != 0;
			break;
		case SDL_TEXTINPUT:
		{
			const char* cursor = native.text.text;
			uint32_t codepoint = 0;
			bool converted = false;
			while (NextUTF8(cursor, codepoint))
			{
				PlatformEvent text = event;
				text.Type = PlatformEventType::TextEntered;
				text.Unicode = codepoint;
				out.push_back(text);
				converted = true;
			}
			return converted;
		}
		case SDL_MOUSEMOTION:
			event.Type = PlatformEventType::MouseMoved;
			event.Position = { native.motion.x, native.motion.y };
			break;
		case SDL_MOUSEBUTTONDOWN:
		case SDL_MOUSEBUTTONUP:
			event.Type = native.type == SDL_MOUSEBUTTONDOWN
				? PlatformEventType::MouseButtonPressed : PlatformEventType::MouseButtonReleased;
			event.Button = ConvertButton(native.button.button);
			event.Position = { native.button.x, native.button.y };
			break;
		case SDL_MOUSEWHEEL:
		{
			event.Type = PlatformEventType::MouseWheelScrolled;
			const float direction = native.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
			event.WheelX = -native.wheel.preciseX * direction;
			event.WheelY = native.wheel.preciseY * direction;
			break;
		}
		default:
			return false;
		}
		out.push_back(event);
		return true;
	}

	bool CanonicalToSDLEvent(const PlatformEvent& event, uint32_t windowId, SDL_Event& out)
	{
		SDL_zerop(&out);
		switch (event.Type)
		{
		case PlatformEventType::Closed:
			out.type = SDL_QUIT;
			return true;
		case PlatformEventType::Resized:
			out.window.type = SDL_WINDOWEVENT;
			out.window.windowID = windowId;
			out.window.event = SDL_WINDOWEVENT_SIZE_CHANGED;
			out.window.data1 = static_cast<int>(event.Size.Width);
			out.window.data2 = static_cast<int>(event.Size.Height);
			return true;
		case PlatformEventType::FocusLost:
		case PlatformEventType::FocusGained:
		case PlatformEventType::MouseEntered:
		case PlatformEventType::MouseLeft:
			out.window.type = SDL_WINDOWEVENT;
			out.window.windowID = windowId;
			out.window.event = event.Type == PlatformEventType::FocusLost ? SDL_WINDOWEVENT_FOCUS_LOST
				: event.Type == PlatformEventType::FocusGained ? SDL_WINDOWEVENT_FOCUS_GAINED
				: event.Type == PlatformEventType::MouseEntered ? SDL_WINDOWEVENT_ENTER : SDL_WINDOWEVENT_LEAVE;
			return true;
		case PlatformEventType::KeyPressed:
		case PlatformEventType::KeyReleased:
			out.key.type = event.Type == PlatformEventType::KeyPressed ? SDL_KEYDOWN : SDL_KEYUP;
			out.key.windowID = windowId;
			out.key.state = event.Type == PlatformEventType::KeyPressed ? SDL_PRESSED : SDL_RELEASED;
			out.key.repeat = event.Repeat ? 1 : 0;
			out.key.keysym.scancode = SDL_SCANCODE_UNKNOWN;
			out.key.keysym.sym = ConvertKeyToSDL(event.KeyCode);
			out.key.keysym.mod = static_cast<SDL_Keymod>(ConvertModifiersToSDL(event.Modifiers));
			return true;
		case PlatformEventType::TextEntered:
		{
			out.text.type = SDL_TEXTINPUT;
			out.text.windowID = windowId;
			const std::string text = EncodeUTF8(event.Unicode);
			SDL_strlcpy(out.text.text, text.c_str(), sizeof(out.text.text));
			return true;
		}
		case PlatformEventType::MouseMoved:
			out.motion.type = SDL_MOUSEMOTION;
			out.motion.windowID = windowId;
			out.motion.x = event.Position.X;
			out.motion.y = event.Position.Y;
			return true;
		case PlatformEventType::MouseButtonPressed:
		case PlatformEventType::MouseButtonReleased:
			out.button.type = event.Type == PlatformEventType::MouseButtonPressed ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
			out.button.windowID = windowId;
			out.button.button = static_cast<Uint8>(ConvertButtonToSDL(event.Button));
			out.button.state = event.Type == PlatformEventType::MouseButtonPressed ? SDL_PRESSED : SDL_RELEASED;
			out.button.x = event.Position.X;
			out.button.y = event.Position.Y;
			return true;
		case PlatformEventType::MouseWheelScrolled:
			out.wheel.type = SDL_MOUSEWHEEL;
			out.wheel.windowID = windowId;
			out.wheel.preciseX = -event.WheelX;
			out.wheel.preciseY = event.WheelY;
			out.wheel.x = static_cast<Sint32>(out.wheel.preciseX);
			out.wheel.y = static_cast<Sint32>(out.wheel.preciseY);
			out.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
			return true;
		default:
			return false;
		}
	}
}
