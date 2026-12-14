#include <algorithm>
#include <cstring>
#include <vector>

// imgui.h has its own #pragma warning(push/pop) (lines 135/4506), so
// don't wrap -- a surrounding push/pop would be consumed by imgui's
// inner pop and trigger C4193. Escape warnings are silenced via
// /wd4127 in CMakeLists.txt.
#include "ImGui/imconfig.h"
#include "ImGui/imgui.h"
// For ImDrawListSharedData (draw-data snapshot clones own one each).
#include "ImGui/imgui_internal.h"
#include "ImGui/backends/imgui_impl_opengl3.h"
#include "ImGui/backends/imgui_impl_sfml3.h"

#include "Fury/Gui.h"
#include "Fury/Console.h"
#include "Fury/RHI/RHIDevice.h"
#include "Fury/RenderThread.h"
#include "Fury/Texture.h"
#include "Fury/Log.h"

#include <SFML/Window.hpp>

#undef DELETE

namespace fury
{
	namespace Gui
	{
		// Which renderer backend draws the UI. Backends whose window is a
		// GL context draw the UI with the GL backend; Metal draws it with
		// the backend's own ImGui renderer (the RHI draws the overlay
		// into the backbuffer pass).
		enum class UiRenderer
		{
			OpenGL3,
			Backend
		};

		static sf::Window *m_Window = nullptr;

		static float m_GlobalScale = 1.0f;

		static UiRenderer m_Renderer = UiRenderer::OpenGL3;

		static std::vector<std::shared_ptr<Texture>> s_RetainForNextSnapshot;

		// Optional Lua-supplied callback invoked inside the main menu bar.
		// Cleared by the launcher before sol::state destruction.
		static std::function<void()> m_MenuBarCallback;

		static bool s_ConsoleOpen = false;
		static bool s_FocusConsole = false;
		static bool s_SuppressGraveText = false;
		static std::vector<std::string> s_ConsoleHistory;
		static int s_ConsoleHistoryIndex = 0;

		int ConsoleInputCallback(ImGuiInputTextCallbackData* data)
		{
			if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory)
			{
				if (s_ConsoleHistory.empty()) return 0;
				if (data->EventKey == ImGuiKey_UpArrow)
					s_ConsoleHistoryIndex = std::max(0, s_ConsoleHistoryIndex - 1);
				else if (data->EventKey == ImGuiKey_DownArrow)
					s_ConsoleHistoryIndex = std::min(static_cast<int>(s_ConsoleHistory.size()), s_ConsoleHistoryIndex + 1);
				std::string value = s_ConsoleHistoryIndex == static_cast<int>(s_ConsoleHistory.size()) ? "" :
					s_ConsoleHistory[s_ConsoleHistoryIndex];
				data->DeleteChars(0, data->BufTextLen);
				data->InsertChars(0, value.c_str());
				return 0;
			}
			if (data->EventFlag != ImGuiInputTextFlags_CallbackCompletion) return 0;
			std::string prefix(data->Buf, static_cast<size_t>(data->CursorPos));
			if (prefix.find_first_of(" \t") != std::string::npos) return 0;
			prefix = ConsoleManager::CanonicalName(prefix);
			std::vector<std::string> candidates;
			for (const ConsoleDescriptor& descriptor : ConsoleManager::Instance().Enumerate())
				if (descriptor.name.compare(0, prefix.size(), prefix) == 0) candidates.push_back(descriptor.name);
			std::sort(candidates.begin(), candidates.end());
			candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
			if (candidates.size() == 1)
			{
				data->DeleteChars(0, data->BufTextLen);
				data->InsertChars(0, (candidates[0] + " ").c_str());
			}
			else if (candidates.size() > 1)
			{
				std::string output = "Candidates:";
				for (const std::string& candidate : candidates) output += " " + candidate;
				Console::AppendOutput(output);
			}
			return 0;
		}

		// Submits one frame of ImGui draw data with the active renderer.
		static void SubmitDrawData(ImDrawData *drawData)
		{
			if (drawData == nullptr) return;
			if (m_Renderer == UiRenderer::Backend)
			{
				if (GRHIDevice != nullptr)
					GRHIDevice->DrawUiOverlay(drawData);
				return;
			}
			ImGui_ImplOpenGL3_RenderDrawData(drawData);
		}

		bool Initialize(sf::Window *window, float scale, float fontScale)
		{
			m_Window = window;
			m_GlobalScale = scale;

			IMGUI_CHECKVERSION();
			ImGui::CreateContext();

			ImGuiIO& io = ImGui::GetIO();
			io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
			// Restrict window dragging to the title bar only. The ImGui
			// default lets a user click+drag on any empty space inside a
			// window to move it, which conflicts with the editor's
			// content-relative input: dragging inside the Viewport's
			// ImGui::Image of the render target counts as "empty space"
			// (Image has no interactive id) and would both rotate the
			// camera AND drag the undocked Viewport window. Title-bar-
			// only matches what users expect from Unity/Unreal/Godot and
			// keeps the Viewport content rect a clean input surface.
			io.ConfigWindowsMoveFromTitleBarOnly = true;

			ImGuiStyle& style = ImGui::GetStyle();
			ImGui::StyleColorsDark(&style);
			// ImGui 1.92 renamed io.FontGlobalScale -> style.FontScaleMain.
			style.FontScaleMain = fontScale;
			style.ScaleAllSizes(scale);

			if (!ImGui_ImplSFML3_Init(window))
			{
				FURYE << "ImGui SFML3 backend init failed";
				return false;
			}

			// A backend whose window is not a GL context (Metal) brings
			// its own ImGui renderer; the RHI draws the overlay into the
			// backbuffer pass.
			if (GRHIDevice != nullptr && GRHIDevice->InitUiRenderer())
			{
				m_Renderer = UiRenderer::Backend;
			}
			else
			{
				m_Renderer = UiRenderer::OpenGL3;
				// 3.3 core matches the GL context the engine already requests.
				if (!ImGui_ImplOpenGL3_Init("#version 330 core"))
				{
					FURYE << "ImGui OpenGL3 backend init failed";
					return false;
				}
			}

			if (m_Renderer == UiRenderer::OpenGL3)
			{
				// Pre-bake one full frame on the main thread (GL is current
				// here, before the render-thread handoff): the font atlas
				// uploads and the backend's device objects get created up
				// front, so neither lands on the render thread later.
				ImGui_ImplSFML3_NewFrame(m_Window, 1.0f / 60.0f);
				ImGui::NewFrame();
				ImGui::Render();
				ImGui_ImplOpenGL3_NewFrame();
				ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
			}
			else
			{
				// Build the atlas and create its backend texture now, before
				// the render thread starts: the backend publishes TexID/Status
				// into the atlas, which ImGui::NewFrame reads on this thread
				// every frame. Runtime font changes need a re-run of this.
				ImGui_ImplSFML3_NewFrame(m_Window, 1.0f / 60.0f);
				ImGui::NewFrame();
				ImGui::Render();
				GRHIDevice->WarmUpUiFontAtlas();
			}

			return true;
		}

		void Shutdown()
		{
			if (ImGui::GetCurrentContext() == nullptr) return;

			if (m_Renderer == UiRenderer::Backend)
			{
				if (GRHIDevice != nullptr)
					GRHIDevice->ShutdownUiRenderer();
			}
			else
			{
				ImGui_ImplOpenGL3_Shutdown();
			}
			ImGui_ImplSFML3_Shutdown();
			ImGui::DestroyContext();
			m_Window = nullptr;
			s_ConsoleOpen = false;
			s_FocusConsole = false;
			s_SuppressGraveText = false;
		}

		void HandleEvent(sf::Event &event)
		{
			if (ImGui::GetCurrentContext() == nullptr) return;
			ImGui_ImplSFML3_ProcessEvent(event);
		}

		bool HandleConsoleEvent(const sf::Event &event)
		{
			if (ImGui::GetCurrentContext() == nullptr) return false;
			if (const auto* key = event.getIf<sf::Event::KeyPressed>())
			{
				if (key->code == sf::Keyboard::Key::Grave)
				{
					if (!s_ConsoleOpen && ImGui::GetActiveID() != 0) return false;
					s_ConsoleOpen = !s_ConsoleOpen;
					s_FocusConsole = s_ConsoleOpen;
					s_SuppressGraveText = true;
					return true;
				}
				if (s_ConsoleOpen && key->code == sf::Keyboard::Key::Escape)
				{
					s_ConsoleOpen = false;
					return true;
				}
			}
			if (const auto* text = event.getIf<sf::Event::TextEntered>())
			{
				if (s_SuppressGraveText && (text->unicode == '`' || text->unicode == '~'))
				{
					s_SuppressGraveText = false;
					return true;
				}
			}
			return s_ConsoleOpen && (event.is<sf::Event::KeyPressed>() || event.is<sf::Event::KeyReleased>() ||
				event.is<sf::Event::TextEntered>());
		}

		bool ConsoleOpen()
		{
			return s_ConsoleOpen;
		}

		void TickConsole()
		{
			if (!s_ConsoleOpen || ImGui::GetCurrentContext() == nullptr) return;
			const ImGuiIO& io = ImGui::GetIO();
			const float height = std::min(260.0f * m_GlobalScale, io.DisplaySize.y * 0.45f);
			ImGui::SetNextWindowPos(ImVec2(0.0f, io.DisplaySize.y - height));
			ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, height));
			if (s_FocusConsole) ImGui::SetNextWindowFocus();
			ImGui::Begin("Developer Console", nullptr,
				ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
				ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking);
			const float input_height = ImGui::GetFrameHeightWithSpacing();
			ImGui::BeginChild("##ConsoleOutput", ImVec2(0.0f, -input_height), false,
				ImGuiWindowFlags_HorizontalScrollbar);
			for (const std::string& entry : Console::RecentOutput())
				ImGui::TextUnformatted(entry.c_str());
			if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f) ImGui::SetScrollHereY(1.0f);
			ImGui::EndChild();

			static char input[512] = {};
			bool reclaim_focus = false;
			if (s_FocusConsole) ImGui::SetKeyboardFocusHere();
			ImGui::PushItemWidth(-FLT_MIN);
			if (ImGui::InputText("##DeveloperConsoleInput", input, sizeof(input),
				ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCompletion |
				ImGuiInputTextFlags_CallbackHistory, ConsoleInputCallback))
			{
				if (input[0] != '\0')
				{
					std::string line = input;
					Console::Submit(line);
					s_ConsoleHistory.push_back(line);
					if (s_ConsoleHistory.size() > 100) s_ConsoleHistory.erase(s_ConsoleHistory.begin());
					s_ConsoleHistoryIndex = static_cast<int>(s_ConsoleHistory.size());
					input[0] = '\0';
				}
				reclaim_focus = true;
			}
			ImGui::PopItemWidth();
			if (reclaim_focus) ImGui::SetKeyboardFocusHere(-1);
			s_FocusConsole = false;
			ImGui::End();
		}

		void NewFrame(float frameTime)
		{
			if (ImGui::GetCurrentContext() == nullptr) return;
			// The GL backend's NewFrame is one-time device setup; after the
			// pre-bake it is a no-op. Post-handoff it must not run on the
			// game thread (it is a GL call).
			if (m_Renderer == UiRenderer::OpenGL3 && RenderThread::Get().MayUseGL())
				ImGui_ImplOpenGL3_NewFrame();
			ImGui_ImplSFML3_NewFrame(m_Window, frameTime);
			ImGui::NewFrame();
		}

		bool WantCaptureMouse()
		{
			if (ImGui::GetCurrentContext() == nullptr) return false;
			return ImGui::GetIO().WantCaptureMouse;
		}

		bool WantCaptureKeyboard()
		{
			if (s_ConsoleOpen) return true;
			if (ImGui::GetCurrentContext() == nullptr) return false;
			return ImGui::GetIO().WantCaptureKeyboard;
		}

		std::pair<bool, bool> Begin(const char* title, bool open)
		{
			bool p_open = open;
			bool visible = ImGui::Begin(title, &p_open);
			return {p_open, visible};
		}

		void End()
		{
			ImGui::End();
		}

		float SliderFloat(const char* label, float current, float vmin, float vmax)
		{
			float v = current;
			ImGui::SliderFloat(label, &v, vmin, vmax);
			return v;
		}

		bool Checkbox(const char* label, bool current)
		{
			bool v = current;
			ImGui::Checkbox(label, &v);
			return v;
		}

		bool Button(const char* label)
		{
			return ImGui::Button(label);
		}

		void Separator()
		{
			ImGui::Separator();
		}

		void Text(const char* str)
		{
			ImGui::Text("%s", str);
		}

		bool BeginMenu(const char* label)
		{
			return ImGui::BeginMenu(label);
		}

		void EndMenu()
		{
			ImGui::EndMenu();
		}

		bool MenuItem(const char* label)
		{
			return ImGui::MenuItem(label);
		}

		std::string InputText(const char* label, const std::string &current, int max_len)
		{
			if (max_len < 1) max_len = 1;
			std::vector<char> buf(static_cast<size_t>(max_len) + 1, 0);
			std::strncpy(buf.data(), current.c_str(), buf.size() - 1);
			ImGui::InputText(label, buf.data(), buf.size());
			return std::string(buf.data());
		}

		void SetMenuBarCallback(std::function<void()> cb)
		{
			m_MenuBarCallback = std::move(cb);
		}

		void InvokeMenuBarCallback()
		{
			if (m_MenuBarCallback) m_MenuBarCallback();
		}

		void CloseWindow()
		{
			// Idempotent: m_Window is null after Shutdown(), and isOpen()
			// returns false once SFML has processed the close. A second
			// Close() call is a no-op rather than a crash.
			if (m_Window != nullptr && m_Window->isOpen())
			{
				m_Window->close();
			}
		}

		void ShowDefault(float /*dt*/)
		{
#if !WITH_EDITOR
			// Editor-less builds keep a minimal main menu bar that only
			// hosts the script-emitted menus (e.g. Camera). With the editor
			// compiled in, Editor::Tick() owns the menu bar end-to-end.
			if (m_MenuBarCallback)
			{
				if (ImGui::BeginMainMenuBar())
				{
					m_MenuBarCallback();
					ImGui::EndMainMenuBar();
				}
			}
#endif
		}

		void Render()
		{
			FURY_RHI_THREAD_GUARD();
			if (ImGui::GetCurrentContext() == nullptr) return;
			ImGui::Render();
			SubmitDrawData(ImGui::GetDrawData());
		}

		// Deep-cloned draw data for one frame. Owned by the caller; the
		// ImGui-owned source lists are recycled next NewFrame. The lists
		// are allocated OUTSIDE ImGui's shared-data registry (a fresh
		// shared data each) so context teardown never sees them.
		struct GuiFrameData
		{
			ImDrawData drawData;
			std::vector<ImDrawList*> lists;
			// Own copy of the atlas texture list: the render thread must not
			// read ImGui's live list, which the game thread rewrites.
			ImVector<ImTextureData*> textures;
			std::vector<std::shared_ptr<Texture>> retainedTextures;
			~GuiFrameData()
			{
				for (auto *l : lists)
					delete l;
			}
		};

		void RetainTextureForNextSnapshot(const std::shared_ptr<Texture> &texture)
		{
			if (texture != nullptr)
				s_RetainForNextSnapshot.push_back(texture);
		}

		std::shared_ptr<void> BuildDrawDataSnapshot()
		{
			if (ImGui::GetCurrentContext() == nullptr) return nullptr;

			ImGui::Render();
			ImDrawData *src = ImGui::GetDrawData();
			if (src == nullptr || !src->Valid) return nullptr;

			auto out = std::make_shared<GuiFrameData>();
			out->retainedTextures = std::move(s_RetainForNextSnapshot);
			s_RetainForNextSnapshot.clear();
			out->drawData.Valid = true;
			out->drawData.DisplayPos = src->DisplayPos;
			out->drawData.DisplaySize = src->DisplaySize;
			out->drawData.FramebufferScale = src->FramebufferScale;
			out->drawData.OwnerViewport = src->OwnerViewport;
			if (src->Textures != nullptr)
				out->textures = *src->Textures;
			out->drawData.Textures = &out->textures;
			for (int i = 0; i < src->CmdListsCount; ++i)
			{
				const ImDrawList *sl = src->CmdLists[i];
				// Own shared data per clone: the source's shared data
				// tracks its lists and asserts non-empty at context
				// teardown; a fresh one never does.
				ImDrawList *dl = new ImDrawList(new ImDrawListSharedData());
				dl->CmdBuffer = sl->CmdBuffer;
				dl->IdxBuffer = sl->IdxBuffer;
				dl->VtxBuffer = sl->VtxBuffer;
				dl->Flags = sl->Flags;
				// The source list is fully written (post-Render); keep the
				// write pointers consistent or AddDrawList asserts.
				dl->_VtxWritePtr = dl->VtxBuffer.Data + dl->VtxBuffer.Size;
				dl->_IdxWritePtr = dl->IdxBuffer.Data + dl->IdxBuffer.Size;

				out->lists.push_back(dl);
				out->drawData.AddDrawList(dl);
			}
			return out;
		}

		void RenderSnapshot(const std::shared_ptr<void> &frame)
		{
			if (ImGui::GetCurrentContext() == nullptr) return;
			auto *data = static_cast<GuiFrameData*>(frame.get());
			if (data == nullptr || !data->drawData.Valid) return;
			if (m_Renderer == UiRenderer::OpenGL3)
				ImGui_ImplOpenGL3_NewFrame();
			SubmitDrawData(&data->drawData);
		}
	}
}
