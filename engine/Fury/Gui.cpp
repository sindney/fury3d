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

#include "Fury/Gui.h"
#include "Fury/Console.h"
#include "Fury/ConsoleInput.h"
#include "Fury/Editor/Editor.h"
#include "Fury/Platform/PlatformImGui.h"
#include "Fury/RHI/RHIDevice.h"
#include "Fury/RenderThread.h"
#include "Fury/RuntimeDiagnostics.h"
#include "Fury/Texture.h"
#include "Fury/Log.h"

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

		static PlatformWindow *m_Window = nullptr;

		static float m_GlobalScale = 1.0f;

		// Reference size of the UI font at scale 1.
		static constexpr float kUiFontSize = 15.0f;

		static UiRenderer m_Renderer = UiRenderer::OpenGL3;

		static std::vector<std::shared_ptr<Texture>> s_RetainForNextSnapshot;

		// Optional Lua-supplied callback invoked inside the main menu bar.
		// Cleared by the launcher before sol::state destruction.
		static std::function<void()> m_MenuBarCallback;

		static bool s_ConsoleOpen = false;
		static bool s_FocusConsole = false;
		static bool s_SuppressGraveText = false;
		static ConsoleInputState s_ConsoleInput;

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

		float GetScale()
		{
			return m_GlobalScale;
		}

		bool Initialize(PlatformWindow *window, float scale, float fontScale)
		{
			m_Window = window;
			m_GlobalScale = scale;
			if (GRHIDevice != nullptr && GRHIDevice->GetBackend() == RHIBackend::WEBGPU)
			{
				FURYI << "ImGui overlay unavailable on WebGPU";
				return false;
			}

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

			// A proportional face reads clearer than the default bitmap font.
			ImFont *ui_font = nullptr;
#if PLATFORM_WINDOWS
			ImFontConfig font_cfg;
			font_cfg.Flags |= ImFontFlags_NoLoadError;
			ui_font = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", kUiFontSize, &font_cfg);
#endif
			if (ui_font == nullptr)
				ui_font = io.Fonts->AddFontDefaultVector();
			io.FontDefault = ui_font;

			ImGuiStyle& style = ImGui::GetStyle();
			ImGui::StyleColorsDark(&style);
			// ImGui 1.92 renamed io.FontGlobalScale -> style.FontScaleMain.
			style.FontScaleMain = fontScale;
			style.ScaleAllSizes(scale);

			if (!InitializeImGuiPlatform(window))
			{
				FURYE << "ImGui platform backend init failed";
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
				if (GRHIDevice != nullptr && GRHIDevice->GetBackend() == RHIBackend::D3D12)
				{
					FURYE << "D3D12 requires its native ImGui renderer";
					return false;
				}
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
				NewImGuiPlatformFrame(m_Window, 1.0f / 60.0f);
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
				NewImGuiPlatformFrame(m_Window, 1.0f / 60.0f);
				ImGui::NewFrame();
				ImGui::Render();
				GRHIDevice->WarmUpUiFontAtlas();
			}

			Diagnostics::SetGuiAvailable(true);
			return true;
		}

		void Shutdown()
		{
			Diagnostics::SetGuiAvailable(false);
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
			ShutdownImGuiPlatform(m_Window);
			ImGui::DestroyContext();
			m_Window = nullptr;
			s_ConsoleOpen = false;
			s_FocusConsole = false;
			s_SuppressGraveText = false;
			s_ConsoleInput = ConsoleInputState();
		}

		void HandleEvent(const PlatformEvent &event)
		{
			if (ImGui::GetCurrentContext() == nullptr) return;
			if (event.Type == PlatformEventType::TextEntered)
			{
				if (s_SuppressGraveText)
				{
					s_SuppressGraveText = false;
					if (event.Unicode == '`' || event.Unicode == '~') return;
				}
			}
			ProcessImGuiPlatformEvent(m_Window, event);
		}

		bool HandleConsoleEvent(const PlatformEvent &event)
		{
			if (ImGui::GetCurrentContext() == nullptr) return false;
			if (event.Type == PlatformEventType::KeyPressed)
			{
				if (event.KeyCode == Key::Grave)
				{
#if WITH_EDITOR
					if (ImGui::GetActiveID() != 0) return false;
					Editor::FocusConsoleInput();
					s_SuppressGraveText = true;
					return true;
#else
					if (!s_ConsoleOpen && ImGui::GetActiveID() != 0) return false;
					s_ConsoleOpen = !s_ConsoleOpen;
					s_FocusConsole = s_ConsoleOpen;
					s_SuppressGraveText = true;
					return true;
#endif
				}
				if (s_ConsoleOpen && event.KeyCode == Key::Escape)
				{
					s_ConsoleOpen = false;
					return true;
				}
			}
			if (event.Type == PlatformEventType::TextEntered)
			{
				if (s_SuppressGraveText && (event.Unicode == '`' || event.Unicode == '~'))
					return true;
			}
			return s_ConsoleOpen && (event.Type == PlatformEventType::KeyPressed
				|| event.Type == PlatformEventType::KeyReleased || event.Type == PlatformEventType::TextEntered);
		}

		bool ConsoleOpen()
		{
			return s_ConsoleOpen;
		}

		void TickConsole()
		{
#if WITH_EDITOR
			return;
#else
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
			if (s_FocusConsole) ImGui::SetKeyboardFocusHere();
			ImGui::PushItemWidth(-FLT_MIN);
			std::string submitted;
			if (ConsoleInputText("##DeveloperConsoleInput", input, sizeof(input), s_ConsoleInput, submitted))
				Console::Submit(submitted);
			ImGui::PopItemWidth();
			s_FocusConsole = false;
			ImGui::End();
#endif
		}

		void TickDiagnostics()
		{
			if (ImGui::GetCurrentContext() == nullptr) return;
			float x = 0.0f;
			float y = 0.0f;
			float width = 0.0f;
			float height = 0.0f;
#if WITH_EDITOR
			if (!Editor::GetViewportContentOrigin(x, y)) return;
			Editor::GetViewportContentSize(width, height);
#else
			const ImGuiViewport* viewport = ImGui::GetMainViewport();
			x = viewport->WorkPos.x;
			y = viewport->WorkPos.y;
			width = viewport->WorkSize.x;
			height = viewport->WorkSize.y;
#endif
			Diagnostics::RenderStats(x, y, width, height, m_GlobalScale);
		}

		void NewFrame(float frameTime)
		{
			if (ImGui::GetCurrentContext() == nullptr) return;
			// The GL backend's NewFrame is one-time device setup; after the
			// pre-bake it is a no-op. Post-handoff it must not run on the
			// game thread (it is a GL call).
			if (m_Renderer == UiRenderer::OpenGL3 && RenderThread::Get().MayUseGL())
				ImGui_ImplOpenGL3_NewFrame();
			NewImGuiPlatformFrame(m_Window, frameTime);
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
			// returns false once the native window has processed the close. A second
			// Close() call is a no-op rather than a crash.
			if (m_Window != nullptr && m_Window->IsOpen())
			{
				m_Window->Close();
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
