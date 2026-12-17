#include <SFML/Window.hpp>

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <future>
#include <optional>
#include <vector>

#include "Fury/BufferManager.h"
#include "Fury/AssetLoader.h"
#include "Fury/AssetStreamingRuntime.h"
#include "Fury/Editor/Editor.h"
#if defined(FURY_UI_TEST_HOST)
#include "Fury/Editor/UiTestHost.h"
#endif
#include "Fury/Engine.h"
#include "Fury/Macros.h"
#include "Fury/Camera.h"
#include "Fury/Console.h"
#include "Fury/ConsoleFeatures.h"
#include "Fury/ConfigLayers.h"
#include "Fury/GLLoader.h"
#include "Fury/GameUI.h"
#include "Fury/GpuDump.h"
#include "Fury/Gui.h"
#include "Fury/InputUtil.h"
#include "Fury/JoyInputUtil.h"
#include "Fury/InstancedMeshStreamer.h"
#include "Fury/Log.h"
#include "Fury/MeshUtil.h"
#include "Fury/PhysicsWorld.h"
#include "Fury/Pipeline.h"
#include "Fury/ProfilerGpu.h"
#include "Fury/RenderMetrics.h"
#include "Fury/RenderUtil.h"
#include "Fury/RenderThread.h"
#include "Fury/RHI/RHIBackend.h"
#include "Fury/Scene.h"
#include "Fury/SceneNode.h"
#include "Fury/ThreadUtil.h"
#include "Fury/Vector4.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#if PLATFORM_WINDOWS
#include <commctrl.h>
#include <windowsx.h>
#include "ImGui/imgui.h"
namespace
{
	HWND s_FurySubclassHwnd = nullptr;

	LRESULT CALLBACK FurySubclassProc(
		HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
		UINT_PTR /*subclassId*/, DWORD_PTR /*refData*/)
	{
		if (msg == WM_SETCURSOR)
		{
			const WORD hit = LOWORD(lParam);
			if (hit != HTCLIENT)
			{
				if (ImGui::GetCurrentContext() != nullptr)
					ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
				DefWindowProcW(hwnd, WM_SETCURSOR, wParam, lParam);
				return TRUE;
			}
			if (ImGui::GetCurrentContext() != nullptr)
				ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
		}
		return DefSubclassProc(hwnd, msg, wParam, lParam);
	}

	void InstallResizeCursorHook(sf::Window &window)
	{
		if (s_FurySubclassHwnd != nullptr) return;
		const sf::WindowHandle hwnd = window.getNativeHandle();
		if (hwnd == nullptr) return;
		SetWindowSubclass(hwnd, FurySubclassProc, 1, 0);
		s_FurySubclassHwnd = hwnd;
	}

	void RemoveResizeCursorHook()
	{
		if (s_FurySubclassHwnd == nullptr) return;
		RemoveWindowSubclass(s_FurySubclassHwnd, FurySubclassProc, 1);
		s_FurySubclassHwnd = nullptr;
	}
}
#else // !PLATFORM_WINDOWS
namespace
{
	void InstallResizeCursorHook(sf::Window &) {}
	void RemoveResizeCursorHook() {}
}
#endif // PLATFORM_WINDOWS

namespace fury
{
#if PLATFORM_MACOS
	// Defined in Engine_dpi_mac.mm (compiled only on macOS).
	float furyGetMacOSBackingScale();
	void furyMacOSPollMouseDelta(float &dx, float &dy);
#endif

	namespace
	{
		// Read the SFML window's back-buffer and write it to `path` as an
		// 8-bit RGBA PNG. Used by the --screenshot debug capture path.
		// Returns true on success.
		// Flip GL-origin rows and write as PNG.
		bool WritePixelsAsPng(const std::string &path,
			const std::vector<unsigned char> &pixels, unsigned int w, unsigned int h)
		{
			if (w == 0 || h == 0)
			{
				FURYE << "WritePixelsAsPng: zero size";
				return false;
			}
			const std::size_t row_bytes = static_cast<std::size_t>(w) * 4;
			// OpenGL's read origin is bottom-left, PNG's is top-left.
			std::vector<unsigned char> flipped(pixels.size());
			for (unsigned int y = 0; y < h; ++y)
			{
				std::memcpy(&flipped[y * row_bytes],
					&pixels[(h - 1 - y) * row_bytes],
					row_bytes);
			}
			const int rc = stbi_write_png(path.c_str(),
				static_cast<int>(w), static_cast<int>(h),
				4, flipped.data(), static_cast<int>(row_bytes));
			if (rc == 0)
			{
				FURYE << "stbi_write_png failed for path '" << path << "'";
				return false;
			}
			return true;
		}

		// Raw back-buffer readback (GL bottom-left origin, unflipped).
		bool ReadBackBuffer(std::vector<unsigned char> &out, unsigned int &w,
			unsigned int &h, sf::Window &window)
		{
			if (GRHIDevice == nullptr)
				return false;
			RHIPixelData data;
			if (!GRHIDevice->ReadbackBackbuffer(data))
				return false;
			w = (unsigned int)data.Width;
			h = (unsigned int)data.Height;
			out = std::move(data.Pixels);
			return true;
		}

		// Contact-sheet atlas: `count` frames in a near-square grid, each
		// vertically flipped (GL origin), written as one PNG.
		bool WriteSeriesAtlas(const std::string &path,
			const std::vector<std::vector<unsigned char>> &frames,
			unsigned int w, unsigned int h)
		{
			const int count = (int)frames.size();
			if (count == 0 || w == 0 || h == 0)
				return false;
			const int cols = (int)std::ceil(std::sqrt((double)count));
			const int rows = (count + cols - 1) / cols;
			const std::size_t srcRow = (std::size_t)w * 4;
			const std::size_t dstRow = srcRow * cols;
			std::vector<unsigned char> atlas(dstRow * h * rows, 0);
			for (int f = 0; f < count; ++f)
			{
				const std::size_t cx = (std::size_t)(f % cols) * w;
				const std::size_t cy = (std::size_t)(f / cols) * h;
				const auto &pix = frames[f];
				for (unsigned int y = 0; y < h; ++y)
				{
					std::memcpy(atlas.data() + (cy + y) * dstRow + cx * 4,
						pix.data() + (std::size_t)(h - 1 - y) * srcRow, srcRow);
				}
			}
			return stbi_write_png(path.c_str(), (int)(w * cols), (int)(h * rows),
				4, atlas.data(), (int)dstRow) != 0;
		}
	}
	Signal<float>::Ptr Engine::OnUpdate = Signal<float>::Create();

	Signal<>::Ptr Engine::OnFixedUpdate = Signal<>::Create();

	namespace { float s_FixedTickAlpha = 0.0f; float s_Time = 0.0f; }

	namespace
	{
		bool s_NeedsFocusSeed = true;
		int s_DroppedUnknownKeys = 0;

		AssetLoader::Limits MakeAssetLoaderLimits(const AssetStreamingConfig& config)
		{
			AssetLoader::Limits limits;
			limits.maxRequests = config.queue_requests;
			limits.maxPendingBytes = config.queue_mib * 1024ull * 1024;
			limits.maxCacheBytes = limits.maxPendingBytes;
			return limits;
		}
	}

	float Engine::GetSystemDPI()
	{
#if PLATFORM_WINDOWS
		return static_cast<float>(GetDpiForSystem()) / 96.0f;
#else
		// 1.0 on macOS/Linux: the OS already scales for Retina; applying
		// the backing factor here double-sizes the UI.
		return 1.0f;
#endif
	}

	bool Engine::Initialize(sf::Window &window, int numThreads, LogLevel level, const char* logfile,
		bool console, const LogFormatter &formatter, bool append)
	{
		Log<0>::Initialize(std::move(level), std::move(logfile), std::move(console), formatter, std::move(append));

		ThreadUtil::Initialize(static_cast<size_t>(numThreads));
		ThreadUtil::Instance()->SetMainThread();
		Editor::InitializeLogSink();
		Console::InitializeLogSink();

		FURY_SET_THREAD_NAME("main");

		ConfigLayers& configLayers = ConfigLayers::Instance();
		configLayers.SetWarningHandler([](const std::string& text) { FURYW << text; });
		// FURY_TRACY=0 disarms collection for this run (no-op when Tracy is
		// not compiled in); the environment outranks every config layer.
		if (const char* env = std::getenv("FURY_TRACY"); env != nullptr && env[0] == '0')
			configLayers.Remember("r.tracy", "0", ConsoleSetBy::Environment);
#if WITH_EDITOR && !defined(FURY_HEADLESS_CLI)
		const bool editorLayers = true;
#else
		const bool editorLayers = false;
#endif
		configLayers.Load(editorLayers);
		configLayers.SetBatchHooks(ConsoleFeatures::BeginRenderStateBatch, ConsoleFeatures::EndRenderStateBatch);
		configLayers.Rebuild(nullptr, "");

		FURYD << ThreadUtil::Instance()->GetWorkerCount() << " thread launched!";
		FURYD << "Window width: " << window.getSize().x << ", height: " << window.getSize().y;

		AssetStreamingConfig startupStreaming;
		std::string streamingError;
		if (!ApplyAssetStreamingEnvironment(startupStreaming, streamingError))
		{
			FURYE << "Invalid streaming configuration: " << streamingError;
			return false;
		}

		MeshUtil::m_UnitQuad = MeshUtil::CreateQuad("quad_mesh", Vector4(-1.0f, -1.0f, 0.0f), Vector4(1.0f, 1.0f, 0.0f));
		MeshUtil::m_UnitCube = MeshUtil::CreateCube("cube_mesh", Vector4(-1.0f), Vector4(1.0f));
		MeshUtil::m_UnitIcoSphere = MeshUtil::CreateIcoSphere("ico_sphere_mesh", 1.0f, 2);
		MeshUtil::m_UnitSphere = MeshUtil::CreateSphere("sphere_mesh", 1.0f, 20, 20);
		MeshUtil::m_UnitCylinder = MeshUtil::CreateCylinder("cylinder_mesh", 1.0f, 1.0f, 1.0f, 4, 10);
		MeshUtil::m_UnitCone = MeshUtil::CreateCylinder("cone_mesh", 0.0f, 1.0f, 1.0f, 4, 10);

		InputUtil::Initialize(window.getSize().x, window.getSize().y);
		JoyInputUtil::Initialize();

		Editor::SetWindowForPersistence(&window);

		// Bootstrap focus state. Windows does not auto-fire WM_SETFOCUS
		// for a window shown via CreateWindowW(WS_VISIBLE), and SFML
		// only maps WM_SETFOCUS / WM_KILLFOCUS -- so without this seed
		// m_WindowFocused stays false on first launch and the editor's
		// drag gate silently fails. Cross-platform: window.hasFocus()
		// is a generic SFML call.
		if (window.hasFocus())
		{
			InputUtil::Instance()->m_WindowFocused = true;
			const sf::Vector2i pos = sf::Mouse::getPosition(window);
			InputUtil::Instance()->m_MousePosition = std::make_pair(static_cast<int>(pos.x), static_cast<int>(pos.y));
			InputUtil::Instance()->OnWindowFocus->Emit(true);
		}

		int flag = gl::LoadGLFunctions();

		RenderUtil::Initialize();

		BufferManager::Initialize();

		// Async asset reads (pak/decompress off-thread); Pump runs per frame
		// in Run(), Flush barriers scene loads.
		AssetLoader::Get().Initialize(MakeAssetLoaderLimits(startupStreaming));

		PhysicsWorld::Initialize();
		PhysicsWorld::Instance()->Subscribe();

		if (flag == 1)
			return true;

		if (flag < 1)
		{
			FURYE << "Failed to load gl functions.";
		}
		else
		{
			FURYE << "Failed to load " << flag - 1 << " gl functions.";
		}

		return false;
	}

	bool Engine::InitGraphics(sf::Window &window, const std::string &luaRhi)
	{
		if (GRHIDevice != nullptr)
			return true;

		// GL context is current on this thread (window.setActive in main.cpp);
		// the render thread takes it over later.

		const RHIBackend backend = RHI::ResolveBackend(luaRhi);

		RHIWindowInfo rhiWindow;
		rhiWindow.Window = &window;

		const auto createAndProbe = [&](RHIBackend b) {
			if (RHI::CreateDevice(b, rhiWindow) == nullptr
				|| !RHI::ProbeActiveDevice(static_cast<int>(window.getSize().x),
					static_cast<int>(window.getSize().y)))
				return false;
			if (b != RHIBackend::OPENGL)
				(void)RHI::ProbeClusteredCompute();
			return true;
		};

		if (!createAndProbe(backend))
		{
			RHI::DestroyDevice();
			if (backend == RHIBackend::OPENGL)
			{
				FURYE << "RHI backend 'opengl' failed to initialize.";
				return false;
			}
			FURYE << "RHI backend '" << RHI::BackendToString(backend)
				<< "' failed to initialize; falling back to 'opengl'";
			if (!createAndProbe(RHIBackend::OPENGL))
			{
				RHI::DestroyDevice();
				FURYE << "RHI fallback to 'opengl' failed to initialize.";
				return false;
			}
		}

		// Build the dummy fallback textures eagerly (GL is current on this
		// thread; afterwards the GetDummyTexture* getters are GL-free and
		// callable from any thread -- e.g. Terrain::Load mid-run).
		(void)GetDummyCubeTexture();
		(void)GetDummyTexture2D();
		(void)GetDummyTexture2DArray();
		(void)GetDummyTexture3D();

		// Projection depth convention follows the active device ([0,1] on
		// Metal/D3D-style backends).
		Matrix4::SetDepthZeroToOne(GRHIDevice->GetCapabilities().NdcDepthZeroToOne);

		// Tracy's GPU context is GL-specific; no-op when Tracy or GPU zones
		// are compiled out.
		if (GRHIDevice->GetBackend() == RHIBackend::OPENGL)
		{
			FURY_GPU_CONTEXT();
		}
		return true;
	}

	void Engine::HandleEvent(sf::Event &event, sf::Window &window)
	{
		auto &inputMgr = InputUtil::Instance();

#ifdef _FURY_GUI_IMP_
		const bool consoleWasOpen = Gui::ConsoleOpen();
		if (Gui::HandleConsoleEvent(event))
		{
			if (consoleWasOpen != Gui::ConsoleOpen()) inputMgr->ResetTransientInputState();
			Gui::HandleEvent(event);
			return;
		}
#endif

		if (event.is<sf::Event::Closed>())
		{
			inputMgr->OnWindowClosed->Emit();
		}
		else if (const auto* resized = event.getIf<sf::Event::Resized>())
		{
			int w = static_cast<int>(resized->size.x);
			int h = static_cast<int>(resized->size.y);
			inputMgr->m_WindowSize.first = w;			inputMgr->m_WindowSize.second = h;
			inputMgr->OnWindowResized->Emit(std::move(w), std::move(h));

			// Keep the render camera's aspect in sync with the window
			// (previously nothing consumed the resize at runtime).
			if (h > 0 && Pipeline::Active != nullptr)
			{
				if (auto camNode = Pipeline::Active->GetCurrentCamera())
				{
					if (auto camera = camNode->GetComponent<Camera>())
						camera->SetAspect(static_cast<float>(w) / static_cast<float>(h));
				}
			}
		}
		else if (event.is<sf::Event::FocusLost>())
		{
			inputMgr->m_WindowFocused = false;
			// Drop all held keys / mouse buttons. While the window is
			// unfocused (e.g. a native file dialog is open) SFML won't
			// deliver release events, so any key held when focus was
			// lost would read as "down" forever after -- the
			// "camera slides backwards after File -> Open" symptom.
			// ResetTransientInputState also flags the focus-gain seed
			// (see s_NeedsFocusSeed below) so the next FocusGained
			// re-seeds the cursor position from the live window.
			inputMgr->ResetTransientInputState();
			inputMgr->OnWindowFocus->Emit(false);
			s_NeedsFocusSeed = true;
			inputMgr->SyncCursorOS();
		}
		else if (event.is<sf::Event::FocusGained>())
		{
			// One-shot cursor seed on every focus-gain transition:
			// re-read the live mouse position so the editor's hit-tests
			// see a real cursor after a focus round trip.
			if (s_NeedsFocusSeed)
			{
				const sf::Vector2i pos = sf::Mouse::getPosition(window);
				int mx = static_cast<int>(pos.x);
				int my = static_cast<int>(pos.y);
				inputMgr->m_MousePosition = std::make_pair(mx, my);
				// ResetTransientInputState re-zeros m_MousePosition;
				// re-write it after the reset so the seed survives.
				inputMgr->ResetTransientInputState();
				inputMgr->m_MousePosition = std::make_pair(mx, my);
				inputMgr->OnMouseMove->Emit(std::move(mx), std::move(my));
				s_NeedsFocusSeed = false;
			}
			inputMgr->m_WindowFocused = true;
			inputMgr->OnWindowFocus->Emit(true);
			inputMgr->SyncCursorOS();
		}
		else if (const auto* text = event.getIf<sf::Event::TextEntered>())
		{
			size_t unicode = static_cast<size_t>(text->unicode);
			inputMgr->OnTextEntered->Emit(std::move(unicode));
		}
		else if (const auto* keyPressed = event.getIf<sf::Event::KeyPressed>())
		{
			auto* key = keyPressed;
#if PLATFORM_WINDOWS
			// Drop unknown / out-of-range key codes to prevent an OOB
			// write into m_KeyDown[]. SFML's Win32 backend returns
			// Key::Unknown (-1) for IME virtual keys (e.g. VK_PROCESSKEY)
			// and the cast to unsigned would index 0xFFFFFFFF.
			if (key->code == sf::Keyboard::Key::Unknown
				|| static_cast<unsigned int>(key->code) >= sf::Keyboard::KeyCount)
			{
				++s_DroppedUnknownKeys;
				return;
			}
#endif
			inputMgr->m_KeyDown[static_cast<unsigned int>(key->code)] = true;
			sf::Keyboard::Key code = key->code;
			inputMgr->OnKeyDown->Emit(std::move(code));
		}
		else if (const auto* keyReleased = event.getIf<sf::Event::KeyReleased>())
		{
			auto* key = keyReleased;
#if PLATFORM_WINDOWS
			if (key->code == sf::Keyboard::Key::Unknown
				|| static_cast<unsigned int>(key->code) >= sf::Keyboard::KeyCount)
			{
				++s_DroppedUnknownKeys;
				return;
			}
#endif
			inputMgr->m_KeyDown[static_cast<unsigned int>(key->code)] = false;
			sf::Keyboard::Key code = key->code;
			inputMgr->OnKeyUp->Emit(std::move(code));
		}
		else if (const auto* wheel = event.getIf<sf::Event::MouseWheelScrolled>())
		{
			// One scroll can deliver several events per frame.
			inputMgr->m_MouseWheel += wheel->delta;
			float delta = wheel->delta;
			int wx = wheel->position.x;
			int wy = wheel->position.y;
			inputMgr->OnMouseWheel->Emit(std::move(delta), std::move(wx), std::move(wy));
		}
		else if (const auto* btnPressed = event.getIf<sf::Event::MouseButtonPressed>())
		{
			auto* btn = btnPressed;
			inputMgr->m_MouseDown[static_cast<unsigned int>(btn->button)] = true;
			sf::Mouse::Button b = btn->button;
			int bx = btn->position.x;
			int by = btn->position.y;
			inputMgr->OnMouseDown->Emit(std::move(b), std::move(bx), std::move(by));
		}
		else if (const auto* btnReleased = event.getIf<sf::Event::MouseButtonReleased>())
		{
			auto* btn = btnReleased;
			inputMgr->m_MouseDown[static_cast<unsigned int>(btn->button)] = false;
			sf::Mouse::Button b = btn->button;
			int bx = btn->position.x;
			int by = btn->position.y;
			inputMgr->OnMouseUp->Emit(std::move(b), std::move(bx), std::move(by));
		}
		else if (const auto* move = event.getIf<sf::Event::MouseMoved>())
		{
			inputMgr->m_MousePosition.first = move->position.x;
			inputMgr->m_MousePosition.second = move->position.y;
			int mx = move->position.x;
			int my = move->position.y;
			inputMgr->OnMouseMove->Emit(std::move(mx), std::move(my));

			// Grabbed cursor (fps look): accumulate relative deltas and
			// recenter only near the window edge. Warping per event races
			// the WindowServer's event creation on macOS (in-flight events
			// read the post-warp center position and zero the delta).
			// macOS does not use this path at all: deltas are polled from
			// CGGetLastMouseDelta per frame (see the Run loop), the cursor
			// is disassociated from the mouse while grabbed.
#if !PLATFORM_MACOS
			static int s_LastX = 0, s_LastY = 0;
			static bool s_WasGrabbed = false, s_SkipCenter = false;
			if (inputMgr->m_CursorGrabbed)
			{
				const sf::Vector2u ws = window.getSize();
				const int cx = static_cast<int>(ws.x / 2);
				const int cy = static_cast<int>(ws.y / 2);
				if (!s_WasGrabbed)
				{
					s_WasGrabbed = true;
					s_SkipCenter = false;
					s_LastX = move->position.x;
					s_LastY = move->position.y;
				}
				if (s_SkipCenter && move->position.x == cx && move->position.y == cy)
				{
					// Warp feedback event; carries no user movement.
					s_SkipCenter = false;
				}
				else
				{
					const int dx = move->position.x - s_LastX;
					const int dy = move->position.y - s_LastY;
					// Events created before a recenter warp arrive with
					// pre-warp positions; against the recentered lastPos
					// they read as one huge phantom delta (the "snaps to
					// 90 deg" jump). Drop spikes and keep lastPos parked
					// so the stream re-syncs on the next sane event.
					const bool spike = std::abs(dx) > 150 || std::abs(dy) > 150;
					if (!spike)
					{
						s_LastX = move->position.x;
						s_LastY = move->position.y;
						if (dx != 0 || dy != 0)
						{
							inputMgr->m_MouseDeltaAccum.first += dx;
							inputMgr->m_MouseDeltaAccum.second += dy;
						}
					}
					if (std::abs(move->position.x - cx) > static_cast<int>(ws.x) / 4 ||
						std::abs(move->position.y - cy) > static_cast<int>(ws.y) / 4)
					{
						sf::Mouse::setPosition(sf::Vector2i(cx, cy), window);
						s_LastX = cx;
						s_LastY = cy;
						s_SkipCenter = true;
					}
				}
			}
			else
			{
				s_WasGrabbed = false;
			}
#endif // !PLATFORM_MACOS
		}
		else if (event.is<sf::Event::MouseEntered>())
		{
			inputMgr->m_MouseInWindow = true;
			inputMgr->OnMouseEnter->Emit(true);
		}
		else if (event.is<sf::Event::MouseLeft>())
		{
			inputMgr->m_MouseInWindow = false;
			inputMgr->OnMouseEnter->Emit(false);
		}

		Gui::HandleEvent(event);
		GameUI::HandleEvent(event);
	}

	void Engine::Update(float dt)
	{
		s_Time += dt;
		ThreadUtil::Instance()->Update();
		OnUpdate->Emit(std::move(dt));
	}

	void Engine::FixedUpdate()
	{
		OnFixedUpdate->Emit();
	}

	void Engine::Shutdown()
	{
#if PLATFORM_WINDOWS
		RemoveResizeCursorHook();
#endif

		// Release GL resources while the context is still alive; statics
		// and singletons would otherwise destruct after it is gone.
		Scene::Active.reset();
		Pipeline::Active.reset();
		MeshUtil::Reset();
		RenderUtil::Instance().reset();
		InstancedMeshStreamer::Get().DeleteBuffers();

		// After Scene::Active: component detach destroys Jolt bodies,
		// which needs the physics world still alive.
		if (PhysicsWorld::Exists())
			PhysicsWorld::Instance().reset();
		PhysicsWorld::ShutdownJoltGlobals();

		AssetStreamingRuntime::Shutdown();
		AssetLoader::Get().Shutdown();

		Editor::Shutdown();
#if defined(FURY_UI_TEST_HOST)
		// asserts on the still-alive ImGui context.
		UiTestHost::Shutdown();
#endif
		Console::ShutdownLogSink();
		Gui::Shutdown();
#if defined(FURY_UI_TEST_HOST)
		// After Gui::Shutdown (ImGui::DestroyContext) per test-engine docs.
		UiTestHost::DestroyEngine();
#endif
		Editor::SetWindowForPersistence(nullptr);

		RHI::DestroyDevice();

		// GameUI shutdown lives in the launcher (main.cpp / Cli.cpp) so
		// RmlUi listener dtors run while the lua_State is still alive.
	}

	std::pair<int, int> Engine::GetGLVersion()
	{
		return std::make_pair<int, int>(gl::GetMajorVersion(), gl::GetMinorVersion());
	}

	float Engine::GetFixedTickAlpha()
	{
		return s_FixedTickAlpha;
	}

	float Engine::GetFixedDt()
	{
		return 1.0f / 25.0f;
	}

	float Engine::GetTime()
	{
		return s_Time;
	}

	static sf::Window *s_RunWindow = nullptr;

	void Engine::SetFpsCap(int fps)
	{
		if (s_RunWindow == nullptr) return;
		s_RunWindow->setFramerateLimit(fps > 0 ? static_cast<unsigned int>(fps) : 0u);
	}

	void Engine::SetVsync(bool enabled)
	{
		if (s_RunWindow == nullptr) return;
		s_RunWindow->setVerticalSyncEnabled(enabled);
	}

	void Engine::SetResolution(int width, int height)
	{
		if (s_RunWindow == nullptr || width <= 0 || height <= 0) return;
		s_RunWindow->setSize(sf::Vector2u(static_cast<unsigned int>(width), static_cast<unsigned int>(height)));
	}

	void Engine::SetTime(float seconds)
	{
		s_Time = seconds;
	}

	namespace { bool s_TracyEnabled = true; }

	void Engine::SetTracyEnabled(bool value)
	{
		s_TracyEnabled = value;
#ifdef TRACY_ENABLE
		profiler::SetArmed(value);
#endif
	}

	bool Engine::IsTracyEnabled()
	{
		return s_TracyEnabled;
	}

	void Engine::Run(sf::Window &window, const EngineCallbacks &cb)
	{
		Run(window, cb, EngineOptions{});
	}

	void Engine::Run(sf::Window &window, const EngineCallbacks &cb, const EngineOptions &opts)
	{
		AssetStreamingConfig streaming = opts.streaming;
		std::string streamingError;
		if (!ApplyAssetStreamingEnvironment(streaming, streamingError, &opts.streaming_cli_overrides) ||
			!streaming.Validate(streamingError))
		{
			FURYE << "Engine::Run: invalid streaming configuration: " << streamingError;
			return;
		}
		AssetLoader::Get().Shutdown();
		AssetLoader::Get().Initialize(MakeAssetLoaderLimits(streaming));

		// Device creation lives here (not in Initialize) so the script's
		// Engine.run { rhi = ... } option can win the resolution chain.
		if (!InitGraphics(window, opts.rhi))
		{
			FURYE << "Engine::Run: graphics initialization failed.";
			return;
		}
		AssetStreamingRuntime::Configure(streaming);
		// The streaming options have no startup window: remember which
		// source set each one so a scene load rebuilds with it.
		{
			size_t optionCount = 0;
			const char* const* optionNames = AssetStreamingOptionNames(optionCount);
			for (size_t i = 0; i < optionCount; ++i)
			{
				const std::string name = optionNames[i];
				std::string environment = "FURY_";
				for (char c : name) environment.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
				ConsoleSetBy source = ConsoleSetBy::Constructor;
				if (opts.streaming_lua_overrides.find(name) != opts.streaming_lua_overrides.end())
					source = ConsoleSetBy::LuaStartup;
				if (std::getenv(environment.c_str()) != nullptr)
					source = ConsoleSetBy::Environment;
				if (opts.streaming_cli_overrides.find(name) != opts.streaming_cli_overrides.end())
					source = ConsoleSetBy::CommandLine;
				if (source != ConsoleSetBy::Constructor)
					ConsoleFeatures::MarkStreamingOptionSource(name, source);
			}
		}
		// The streaming runtime is up: re-apply the layers onto it.
		Scene::ApplyConfigLayers(Scene::Active);
		const bool renderThread = RenderThread::ResolveEnabled(opts.render_thread);
		ConsoleManager::Instance().CloseStartupWindow();

		if (cb.OnInit) cb.OnInit();


		// Compute the effective gui_scale from the system DPI. The caller
		// can opt into system-DPI scaling by passing gui_scale = 0.0f
		// (sentinel for "use system DPI") or by passing
		// dpi_aware_override = true to compose the system DPI with an
		// explicit gui_scale. The effective gui_font_scale follows the
		// same sentinel so the font density tracks the widget layout
		// on HiDPI displays -- without this, widgets are 2x but text
		// is still 1x and the editor looks "small". See
		// platform-window-dpi spec.
		const float systemDpi = GetSystemDPI();
		float effectiveScale = opts.gui_scale;
		const char *scaleSource = "explicit";
		if (opts.gui_scale == 0.0f)
		{
			effectiveScale = systemDpi;
			scaleSource = "system DPI";
		}
		else if (opts.dpi_aware_override)
		{
			effectiveScale = opts.gui_scale * systemDpi;
			scaleSource = "explicit * system DPI";
		}

		float effectiveFontScale = opts.gui_font_scale;
		if (opts.gui_font_scale == 0.0f) effectiveFontScale = effectiveScale;

#if defined(FURY_UI_TEST_HOST)
		// UI tests run at a fixed scale so layouts are reproducible.
		effectiveScale = UiTestHost::ForceGuiScale(effectiveScale);
		effectiveFontScale = UiTestHost::ForceGuiScale(effectiveFontScale);
#endif

#ifdef _FURY_GUI_IMP_
		Gui::Initialize(&window, effectiveScale, effectiveFontScale);

#if defined(FURY_UI_TEST_HOST)
		// Test engine attaches to the editor's ImGui context after
		// Gui::Initialize and before Editor::Initialize, whose
		// LoadIniSettingsFromDisk must see the redirected ini filename.
		UiTestHost::Initialize();
#endif
		Editor::Initialize();
#endif
		// Game UI (RmlUi) is active in every binary, editor or player.
		GameUI::Initialize(&window, effectiveScale);

		s_RunWindow = &window;
		InputUtil::Instance()->BindWindow(&window);

		FURYD << "render thread: " << (renderThread ? "on" : "off");
		auto &renderThreadInst = RenderThread::Get();
		// One frame body, two schedulings: render thread when enabled,
		// inline on this thread when not.
		FrameExecutor frameExecutor = [&window](FramePacket &packet)
		{
			AssetStreamingRuntime::ActivateFrame(packet);
			RenderUtil::Instance()->BeginFrame();
			if (GRHIDevice != nullptr)
				GRHIDevice->BeginFrame();
			if (packet.pipeline)
				packet.pipeline->ExecutePacket(packet);
			for (auto &job : packet.overlayJobs)
				job();
			GameUI::RenderSnapshot(packet.uiFrame);
			Gui::RenderSnapshot(packet.guiFrame);
			RenderUtil::Instance()->EndFrame();
			if (GRHIDevice != nullptr)
			{
				GRHIDevice->EndFrame();
#if defined(FURY_UI_TEST_HOST)
				UiTestHost::PreSwap();
#endif
				GRHIDevice->Present();
#if defined(FURY_UI_TEST_HOST)
				UiTestHost::PostSwap();
#endif
				RHI::RunRequestedVisibilityProbe();
			}
			else
			{
#if defined(FURY_UI_TEST_HOST)
				UiTestHost::PreSwap();
#endif
				window.display();
#if defined(FURY_UI_TEST_HOST)
				UiTestHost::PostSwap();
#endif
			}
			FURY_GPU_COLLECT();
			FURY_FRAME;
			AssetStreamingRuntime::DeactivateFrame();
		};
		renderThreadInst.SetExecutor(frameExecutor);
		if (renderThread)
			renderThreadInst.Start(window, frameExecutor);

#if PLATFORM_WINDOWS
		InstallResizeCursorHook(window);
#endif

		window.setFramerateLimit(opts.max_fps < 0 ? 0u : static_cast<unsigned int>(opts.max_fps));
		FURYD << "framerate cap: " << opts.max_fps;
		FURYD << "gui_scale: " << opts.gui_scale << " (" << scaleSource << ")"
		      << ", effective: " << effectiveScale;
		FURYD << "gui_font_scale: " << opts.gui_font_scale
		      << ", effective: " << effectiveFontScale;
		FURYD << "system DPI: " << systemDpi;
		FURYD << "dpi_aware_override: " << opts.dpi_aware_override;

		const std::int32_t SKIP_TICKS = 1000 / 25;       // 25 Hz fixed
		const int MAX_FRAMESKIP = 5;

		sf::Clock clock;
		std::int32_t next_game_tick = clock.getElapsedTime().asMilliseconds();
		bool running = true;
		int frame_index = 0;

		// --screenshot-series state: captured frames + a pinned size
		std::vector<std::vector<unsigned char>> seriesFrames;
		unsigned int seriesW = 0;
		unsigned int seriesH = 0;

		while (window.isOpen() && running)
		{
			renderThreadInst.BeginLoopFrame();

			// The scroll delta is per-frame, not latched.
			InputUtil::Instance()->ClearMouseWheel();

			while (const std::optional event = window.pollEvent())
			{
				if (event->is<sf::Event::Closed>())
				{
					running = false;
					break;
				}
				sf::Event ev = *event;
				HandleEvent(ev, window);
			}

#if PLATFORM_MACOS
			// Grabbed-cursor look input on macOS: polled raw HID deltas
			// (position events are center-locked while disassociated).
			if (InputUtil::Instance()->GetCursorGrabbed() && InputUtil::Instance()->GetWindowFocused())
			{
				float mdx = 0.0f, mdy = 0.0f;
				furyMacOSPollMouseDelta(mdx, mdy);
				if (mdx != 0.0f || mdy != 0.0f)
				{
					InputUtil::Instance()->m_MouseDeltaAccum.first += static_cast<int>(mdx);
					InputUtil::Instance()->m_MouseDeltaAccum.second += static_cast<int>(mdy);
				}
			}
#endif

			int numLoops = 0;
			{
				FURY_ZONE_NAMED("FixedUpdate");
				while (clock.getElapsedTime().asMilliseconds() > next_game_tick && numLoops < MAX_FRAMESKIP && running)
				{
					if (cb.OnFixedUpdate) cb.OnFixedUpdate();
					FixedUpdate();
					next_game_tick += SKIP_TICKS;
					numLoops++;
				}
			}

		// Render interpolation alpha between the last and next fixed
		// tick (the FixedUpdate loop above). Clamped to [0,1) so a
		// long stall doesn't overshoot.
		{
				std::int32_t now_ms = clock.getElapsedTime().asMilliseconds();
				std::int32_t last_tick_ms = next_game_tick - SKIP_TICKS;
				float a = static_cast<float>(now_ms - last_tick_ms) / static_cast<float>(SKIP_TICKS);
				if (a < 0.0f) a = 0.0f;
				else if (a >= 1.0f) a = 0.999999f;
				s_FixedTickAlpha = a;
			}

			std::int32_t elapsed = clock.getElapsedTime().asMilliseconds();
			next_game_tick -= elapsed;

			// Wall-clock dt (real seconds since last frame). The fixed-tick
			// loop above uses `clock` directly; we restart it here AFTER
			// reading the elapsed-ms slice so the next iteration's
			// `clock.getElapsedTime()` measures from this point. Scripts
			// can sum dt across frames to get true elapsed seconds.
			float dt = clock.restart().asSeconds();
			RenderMetrics::SetGameFrameTime(static_cast<double>(dt));

		{
			FURY_ZONE_NAMED("Gui::NewFrame");
			Gui::NewFrame(dt);
		}
		// Editor::Tick must run AFTER Gui::NewFrame and BEFORE the user
		// on_update callback. Editor::Tick builds the editor's ImGui
		// windows (menu bar, dockspace, built-in windows, gizmo) into the
		// current frame's draw lists.
		{
			FURY_ZONE_NAMED("Editor::Tick");
			Editor::Tick();
		}
		{
			FURY_ZONE_NAMED("Lua+Render");
			Console::Drain();
			if (cb.OnUpdate) cb.OnUpdate(dt);
		}
		{
			FURY_ZONE_NAMED("Engine::Update");
			JoyInputUtil::Instance()->PollState();
			Update(dt);
			GameUI::Update(dt);
		}

		// Editor post-render hook: drives the viewport-picking state
		// machine and the selection-visualization overlay after the user
		// pipeline has rendered the 3D scene and before Gui::Render
		// flushes ImGui draws. With WITH_EDITOR=OFF this resolves to an
		// inline no-op.
		{
			FURY_ZONE_NAMED("Editor::TickPostRender");
			Editor::TickPostRender();
		}
#ifdef _FURY_GUI_IMP_
		Gui::TickDiagnostics();
		Gui::TickConsole();
#endif

#if defined(FURY_UI_TEST_HOST)
		// Game-thread pump: after editor/Lua UI submission, before the
		// draw snapshot below is cloned. The test coroutine itself runs
		// via the engine's ImGui EndFrame hook inside BuildDrawDataSnapshot.
		UiTestHost::Pump();
#endif

		// Build the GUI draw data on the game thread (the GL submission
		// happens inside the frame executor on the GL thread). ImGui
		// composites on top of the 3D scene -- including the Viewport
		// window's ImGui::Image, which samples the scene's offscreen
		// render target.
		std::shared_ptr<void> guiFrame;
		std::shared_ptr<void> uiFrame;
		{
			FURY_ZONE_NAMED("Gui::Render");
			guiFrame = Gui::BuildDrawDataSnapshot();
			uiFrame = GameUI::BuildDrawSnapshot();
		}

		// Loop tail: take the packet staged by Pipeline::Execute (or an
		// empty GUI-only one) and submit it -- to the render thread, or
		// inline right here when threading is off (identical executor).
		FramePacket *packet = renderThreadInst.TakeStagedPacket();
		if (packet == nullptr)
		{
			packet = renderThreadInst.AcquirePacket();
			packet->Reset();
		}
		packet->guiFrame = guiFrame;
		packet->uiFrame = uiFrame;
		AssetStreamingRuntime::RetainFrame(*packet);
		{
			FURY_ZONE_NAMED("SubmitFrame");
			if (renderThread)
				renderThreadInst.SubmitFrame(packet);
			else
				renderThreadInst.ExecuteInline(*packet);
		}
			{
				FURY_ZONE_NAMED("RenderThread::Poll");
				FrameResult frameResult;
				while (renderThreadInst.PollFrameResult(frameResult))
				{
					if (Pipeline::Active)
						Pipeline::Active->UpdateShadowTextureCache(frameResult.shadowTextures);
				}
			}

			// Async asset-read completions (main-thread delivery).
			AssetLoader::Get().Pump();
			AssetStreamingRuntime::CompleteFrame((uint64_t)frame_index);
			AssetStreamingRuntime::Pump(s_Time);

			// End-of-frame summary of dropped key events. One FURYW
			// line per overflow frame; an active IME can produce
			// hundreds per frame so per-event logging is too chatty.
			if (s_DroppedUnknownKeys > 0)
			{
				FURYW << "rejected " << s_DroppedUnknownKeys
					<< " invalid KeyPressed/KeyReleased events this frame";
				s_DroppedUnknownKeys = 0;
			}

			// Post-present back-buffer capture: inline readback when
			// single-threaded, round-trip through the render thread
			// when threaded.
			auto captureBackBuffer = [&](std::vector<unsigned char> &pixels,
				unsigned int &w, unsigned int &h) -> bool
			{
				if (renderThread)
				{
					RenderThread::ReadbackRequest rb;
					if (!renderThreadInst.CaptureBackBuffer(rb))
						return false;
					pixels = std::move(*rb.pixels);
					w = rb.w;
					h = rb.h;
					return true;
				}
				return ReadBackBuffer(pixels, w, h, window);
			};

			++frame_index;
			if (!opts.screenshot_path.empty() && frame_index == opts.screenshot_frame)
			{
				std::vector<unsigned char> pixels;
				unsigned int w = 0, h = 0;
				const bool ok = captureBackBuffer(pixels, w, h)
					&& WritePixelsAsPng(opts.screenshot_path, pixels, w, h);
				if (ok)
				{
					FURYI << "captured screenshot to " << opts.screenshot_path
						<< " at frame " << frame_index;
					if (opts.exit_code_out) *opts.exit_code_out = 0;
				}
				else
				{
					FURYE << "screenshot capture failed for path '"
						<< opts.screenshot_path << "'";
					if (opts.exit_code_out) *opts.exit_code_out = 1;
				}
				running = false;
			}

			// --gpu-dump: render-target readbacks + render-graph JSON for one
			// frame; on the render thread when threaded (device calls are
			// render-thread bound), blocking like the screenshot round-trip.
			if (!opts.gpu_dump_dir.empty() && frame_index == opts.gpu_dump_frame)
			{
				bool ok = false;
				if (renderThread)
				{
					renderThreadInst.Flush();
					std::promise<bool> done;
					std::future<bool> wait = done.get_future();
					FramePacket *dumpPacket = packet;
					renderThreadInst.EnqueueJob([&opts, dumpPacket, &done]()
					{
						done.set_value(GpuDump::Write(opts.gpu_dump_dir, *dumpPacket));
					});
					ok = wait.get();
				}
				else
				{
					ok = GpuDump::Write(opts.gpu_dump_dir, *packet);
				}
				if (ok)
				{
					FURYI << "gpu dump written to " << opts.gpu_dump_dir
						<< " at frame " << frame_index;
					if (opts.exit_code_out) *opts.exit_code_out = 0;
				}
				else
				{
					FURYE << "gpu dump failed for '" << opts.gpu_dump_dir << "'";
					if (opts.exit_code_out) *opts.exit_code_out = 1;
				}
				running = false;
			}

			// --screenshot-series: capture every opts.series_interval frames
			// (starting at --screenshot-frame), then write one atlas and exit
			if (!opts.screenshot_series_path.empty() && opts.series_count > 0 &&
				opts.series_interval > 0 &&
				frame_index >= opts.screenshot_frame &&
				(frame_index - opts.screenshot_frame) % opts.series_interval == 0 &&
				(int)seriesFrames.size() < opts.series_count)
			{
				std::vector<unsigned char> pix;
				unsigned int w = 0, h = 0;
				if (captureBackBuffer(pix, w, h))
				{
					if (seriesFrames.empty())
					{
						seriesW = w;
						seriesH = h;
					}
					if (w == seriesW && h == seriesH)
						seriesFrames.push_back(std::move(pix));
				}
				if ((int)seriesFrames.size() == opts.series_count)
				{
					const bool ok = WriteSeriesAtlas(opts.screenshot_series_path,
						seriesFrames, seriesW, seriesH);
					if (ok)
					{
						FURYI << "captured " << opts.series_count << "-frame series to "
							<< opts.screenshot_series_path << " (frames "
							<< opts.screenshot_frame << ".."
							<< opts.screenshot_frame + opts.series_count * opts.series_interval - 1
							<< ")";
						if (opts.exit_code_out) *opts.exit_code_out = 0;
					}
					else
					{
						FURYE << "series atlas write failed for '"
							<< opts.screenshot_series_path << "'";
						if (opts.exit_code_out) *opts.exit_code_out = 1;
					}
					running = false;
				}
			}
		}

		if (renderThread)
		renderThreadInst.Stop();

	if (cb.OnShutdown) cb.OnShutdown();
	}
}
