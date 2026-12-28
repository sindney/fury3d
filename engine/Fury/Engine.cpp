#include <cctype>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <future>
#include <memory>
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
#include "Fury/GameUIRenderer.h"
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
#include "Fury/Texture.h"
#include "Fury/Vector4.h"
#if !PLATFORM_EMSCRIPTEN
#include "Fury/BrandingData.h"
#if FURY_RHI_WEBGPU
#include "Fury/RHI/WebGPU/RHIWebGPUDevice.h"
#include "Fury/RHI/WebGPU/WebGPUShaderModule.h"
#include "Fury/RHI/WebGPU/WgpuCompat.h"
#include "Fury/RHI/WebGPU/StartupSplashShader.h"
#endif
#endif
#include "Fury/RHI/RHIDevice.h"
#include "Fury/RHI/RHICommandList.h"

#include "stb_image.h"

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

	void InstallResizeCursorHook(fury::PlatformWindow &window)
	{
		if (s_FurySubclassHwnd != nullptr) return;
		const fury::NativeWindowDesc native = window.GetNativeWindowDesc();
		const HWND hwnd = reinterpret_cast<HWND>(native.Window);
		if (native.Type != fury::NativeWindowType::Win32 || hwnd == nullptr) return;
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
	void InstallResizeCursorHook(fury::PlatformWindow &) {}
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
			unsigned int &h, PlatformWindow &window)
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
		int s_DroppedUnknownKeys = 0;
		bool s_SingleThreadedServices = false;

		AssetLoader::Limits MakeAssetLoaderLimits(const AssetStreamingConfig& config)
		{
			AssetLoader::Limits limits;
			limits.maxRequests = config.queue_requests;
			limits.maxPendingBytes = config.queue_mib * 1024ull * 1024;
			limits.maxCacheBytes = limits.maxPendingBytes;
			return limits;
		}

		struct EngineRunState
		{
			EngineRunState(PlatformWindow& window, const EngineCallbacks& callbacks, const EngineOptions& options)
				: window(window), callbacks(callbacks), options(options) {}

			PlatformWindow& window;
			EngineCallbacks callbacks;
			EngineOptions options;
			bool renderThread = false;
			bool running = true;
			int frameIndex = 0;
			std::chrono::steady_clock::time_point clock;
			std::int32_t nextGameTick = 0;
			std::vector<std::vector<unsigned char>> seriesFrames;
			unsigned int seriesW = 0;
			unsigned int seriesH = 0;
		};

		std::unique_ptr<EngineRunState> s_RunState;
	}

#if !PLATFORM_EMSCRIPTEN
	namespace
	{
		struct StartupSplashState
		{
			std::atomic<bool> Active{ false };
			RHIShaderModuleRef Module;
			RHIBufferRef Quad;
			RHITextureRef Logo;
			bool Attempted = false;
			int OnlyFrames = 0;
			int HoldFrames = 0;
		};
		StartupSplashState s_Splash;

		const char *kSplashVert = R"(#version 330 core
layout(location = 0) in vec3 a_pos;
uniform vec2 uScale;
out vec2 vUV;
void main()
{
	vUV = vec2(a_pos.x * 0.5 + 0.5, 0.5 - a_pos.y * 0.5);
	gl_Position = vec4(a_pos.xy * uScale, 0.0, 1.0);
}
)";

		const char *kSplashFrag = R"(#version 330 core
uniform sampler2D uLogo;
uniform int uEncode;
in vec2 vUV;
out vec4 fragColor;
void main()
{
	vec4 c = texture(uLogo, vUV);
	if (uEncode != 0)
	{
		vec3 linear = mix(c.rgb / 12.92, pow((c.rgb + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c.rgb));
		fragColor = vec4(linear * c.a, 1.0);
	}
	else
	{
		fragColor = vec4(c.rgb * c.a, 1.0);
	}
}
)";

		void EnsureSplashResources()
		{
			if (s_Splash.Attempted || GRHIDevice == nullptr)
				return;
			s_Splash.Attempted = true;

			auto sourceBlob = [](const char *text) {
				RHIShaderBlob blob;
				blob.IsSource = true;
				blob.Data.assign(text, text + std::strlen(text));
				return blob;
			};
#if FURY_RHI_WEBGPU
			if (GRHIDevice->GetBackend() == RHIBackend::WEBGPU)
			{
				webgpu::WgpuContext &context = static_cast<RHIWebGPUDevice *>(GRHIDevice)->GetContext();
				const ShaderModuleCompile compiled = BuildStartupSplashWgslCompile();
				auto makeModule = [](webgpu::WgpuContext &ctx, const std::string &wgsl, const char *label) {
					WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
					source.code = { wgsl.c_str(), WGPU_STRLEN };
					WGPUShaderModuleDescriptor desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
					desc.label = { label, WGPU_STRLEN };
					desc.nextInChain = &source.chain;
					return wgpuDeviceCreateShaderModule(ctx.Device, &desc);
				};
				WGPUShaderModule vertexModule = makeModule(context, compiled.vertex.wgsl, "StartupSplash.vert");
				WGPUShaderModule fragmentModule = makeModule(context, compiled.fragment.wgsl, "StartupSplash.frag");
				if (vertexModule != nullptr && fragmentModule != nullptr)
					s_Splash.Module = std::make_shared<WebGPUShaderModule>(context, compiled, vertexModule, fragmentModule);
				else
				{
					if (vertexModule != nullptr)
						wgpuShaderModuleRelease(vertexModule);
					if (fragmentModule != nullptr)
						wgpuShaderModuleRelease(fragmentModule);
				}
			}
			else
#endif
			{
				s_Splash.Module = GRHIDevice->CreateShaderModule("StartupSplash",
					sourceBlob(kSplashVert), sourceBlob(kSplashFrag), RHIShaderBlob());
			}
			if (s_Splash.Module == nullptr || !s_Splash.Module->IsValid())
			{
				s_Splash.Module = nullptr;
				FURYW << "Startup splash: logo shader unavailable, clearing pure black";
			}

			const float quadVerts[] = {
				-1.0f, -1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f,
				-1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f, -1.0f, 1.0f, 0.0f
			};
			RHIBufferDesc vboDesc;
			vboDesc.Name = "StartupSplash/quad";
			vboDesc.Type = RHIBufferType::VERTEX;
			vboDesc.Stride = 12;
			vboDesc.Size = sizeof(quadVerts);
			s_Splash.Quad = GRHIDevice->CreateBuffer(vboDesc, quadVerts);

			int w = 0, h = 0;
			unsigned char *rgba = stbi_load_from_memory(branding::kBrandLogoPng,
				static_cast<int>(sizeof(branding::kBrandLogoPng)), &w, &h, nullptr, 4);
			if (rgba != nullptr && w > 0 && h > 0)
			{
				RHITextureDesc texDesc;
				texDesc.Name = "StartupSplash/logo";
				texDesc.Width = w;
				texDesc.Height = h;
				texDesc.Format = TextureFormat::RGBA8;
				texDesc.MipLevels = 1;
				texDesc.Sampler.Filter = FilterMode::LINEAR;
				texDesc.Sampler.Wrap = WrapMode::CLAMP_TO_EDGE;
				s_Splash.Logo = GRHIDevice->CreateTexture(texDesc);
				if (s_Splash.Logo != nullptr)
					GRHIDevice->UpdateTexture(s_Splash.Logo, rgba, static_cast<size_t>(w) * h * 4);
			}
			if (rgba != nullptr)
				stbi_image_free(rgba);
		}

		void DrawSplashBackbuffer(WindowSize size)
		{
			const int w = static_cast<int>(size.Width);
			const int h = static_cast<int>(size.Height);
			if (GRHIDevice == nullptr || w <= 0 || h <= 0)
				return;
			EnsureSplashResources();
			auto *cmd = GRHIDevice->GetCommandList();
			const bool linearOut = GRHIDevice->GetBackend() == RHIBackend::VULKAN
				&& !GRHIDevice->GetCapabilities().SupportsUnormBackbufferView;
			cmd->EndRenderTargets();
			cmd->SetSRGBWriteEnabled(linearOut);
			cmd->BeginBackbuffer(w, h, ClearMode::COLOR, Color(0.0f, 0.0f, 0.0f, 1.0f));
			cmd->SetViewport(0, 0, w, h);
			if (s_Splash.Module != nullptr && s_Splash.Quad != nullptr && s_Splash.Logo != nullptr)
			{
				const float side = 0.48f * static_cast<float>(w < h ? w : h);
				cmd->BindShaderModule(s_Splash.Module);
				cmd->SetRasterState(BlendMode::REPLACE, CompareMode::ALWAYS, false, false, CullMode::NONE);
				cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
				cmd->SetTexture("uLogo", s_Splash.Logo);
				cmd->SetUniformFloat("uScale", side / static_cast<float>(w), side / static_cast<float>(h));
				cmd->SetUniformInt("uEncode", linearOut ? 1 : 0);

				RHIMeshGeometryDesc geometry;
				geometry.MeshName = "StartupSplash/quad";
				geometry.ChannelCount = 1;
				geometry.Channels[0].Name = "a_pos";
				geometry.Channels[0].Attrib = s_Splash.Module->ResolveAttribLocation("a_pos");
				geometry.Channels[0].Buffer = s_Splash.Quad;
				geometry.Channels[0].Components = 3;
				geometry.Channels[0].Dirty = false;
				geometry.Channels[0].Empty = false;
				geometry.Channels[0].Integer = false;
				cmd->SetMeshGeometry(geometry);
				cmd->Draw(6);
				cmd->BindShaderModule(nullptr);
				cmd->SetRasterState(BlendMode::REPLACE, CompareMode::LESS, true, true, CullMode::BACK);
			}
			cmd->EndRenderTargets();
		}

		void PresentSplashOnOwnerThread(PlatformWindow &window)
		{
			if (!s_Splash.Active.load(std::memory_order_acquire) || GRHIDevice == nullptr)
				return;
			if (!RenderThread::Get().MayUseGL())
				return;
			const WindowSize size = window.GetSize();
			if (size.Width == 0 || size.Height == 0)
				return;
			GRHIDevice->BeginFrame();
			DrawSplashBackbuffer(size);
			GRHIDevice->EndFrame();
			GRHIDevice->Present();
		}

		void StartSplash(PlatformWindow &window)
		{
#if defined(FURY_UI_TEST_HOST)
			return;
#else
			const char *holdEnv = std::getenv("FURY_STARTUP_SPLASH_HOLD_FRAMES");
			s_Splash.HoldFrames = holdEnv != nullptr ? std::max(0, std::atoi(holdEnv)) : 0;
			s_Splash.OnlyFrames = 0;
			s_Splash.Active.store(true, std::memory_order_release);
			PresentSplashOnOwnerThread(window);
#endif
		}

		void ReleaseSplashResources()
		{
			s_Splash.Active.store(false, std::memory_order_release);
			s_Splash.Module = nullptr;
			s_Splash.Quad = nullptr;
			s_Splash.Logo = nullptr;
			s_Splash.Attempted = false;
		}
	}
#endif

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

	bool Engine::Initialize(PlatformWindow &window, int numThreads, LogLevel level, const char* logfile,
		bool console, const LogFormatter &formatter, bool append)
	{
		Log<0>::Initialize(std::move(level), std::move(logfile), std::move(console), formatter, std::move(append));

		ThreadUtil::Initialize(static_cast<size_t>(numThreads));
		ThreadUtil::Instance()->SetMainThread();
		s_SingleThreadedServices = numThreads == 0;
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
		const WindowSize initialWindowSize = window.GetSize();
		FURYD << "Window width: " << initialWindowSize.Width << ", height: " << initialWindowSize.Height;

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

		InputUtil::Initialize(initialWindowSize.Width, initialWindowSize.Height);
		JoyInputUtil::Initialize();
		BindWindowForGraphics(window);

		RenderUtil::Initialize();

		BufferManager::Initialize();

		// Async asset reads (pak/decompress off-thread); Pump runs per frame
		// in Run(), Flush barriers scene loads.
		AssetLoader::Get().Initialize(MakeAssetLoaderLimits(startupStreaming),
			s_SingleThreadedServices ? AssetLoader::Mode::Inline : AssetLoader::Mode::Worker);

		PhysicsWorld::Initialize(numThreads == 0);
		PhysicsWorld::Instance()->Subscribe();
		return true;
	}

	void Engine::BindWindowForGraphics(PlatformWindow &window)
	{
		const WindowSize size = window.GetSize();
		auto& input = InputUtil::Instance();
		input->m_WindowSize = { static_cast<int>(size.Width), static_cast<int>(size.Height) };
		input->BindWindow(&window);
		JoyInputUtil::Instance()->BindWindow(&window);
		Editor::SetWindowForPersistence(&window);

		static bool bootstrapped = false;
		if (bootstrapped || !window.IsOpen()) return;
		bootstrapped = true;
		if (window.HasFocus())
		{
			input->m_WindowFocused = true;
			const PlatformPoint pos = window.GetMousePosition();
			input->m_MousePosition = std::make_pair(pos.X, pos.Y);
			input->OnWindowFocus->Emit(true);
		}
	}

	namespace
	{
		PlatformGLContext* s_GLLoadContext = nullptr;

		void* LoadPlatformGLProc(const char* name)
		{
			return s_GLLoadContext != nullptr ? s_GLLoadContext->GetProcAddress(name) : nullptr;
		}

		int LoadGLFunctionsForWindow(PlatformWindow& window)
		{
			s_GLLoadContext = window.GetGLContext();
			const int result = gl::LoadGLFunctions(&LoadPlatformGLProc);
			s_GLLoadContext = nullptr;
			return result;
		}
	}

	bool Engine::InitGraphics(PlatformWindow &window, const std::string &luaRhi)
	{
		if (GRHIDevice != nullptr)
		{
#if PLATFORM_EMSCRIPTEN
			(void)RHI::ResolveBackend(luaRhi);
#endif
			Matrix4::SetDepthZeroToOne(GRHIDevice->GetCapabilities().NdcDepthZeroToOne);
			(void)GetDummyCubeTexture();
			(void)GetDummyTexture2D();
			(void)GetDummyTexture2DArray();
			(void)GetDummyTexture3D();
			return true;
		}

		// GL context is current on this thread (window.setActive in main.cpp);
		// the render thread takes it over later.

		const RHIBackend backend = RHI::ResolveBackend(luaRhi);

		auto createNativeWindow = [&](WindowGraphicsApi api) {
			WindowCreateDesc desc = window.GetConfiguration();
			desc.GraphicsApi = api;
			const bool contextMismatch = window.IsOpen()
				&& ((api == WindowGraphicsApi::OpenGL) != (window.GetGLContext() != nullptr));
			if (contextMismatch) window.Close();
			window.Configure(desc);
			if (!window.IsOpen() && !window.Create(desc))
			{
				FURYE << "Failed to create " << window.GetBackendName() << " native window ("
					<< (api == WindowGraphicsApi::OpenGL ? "opengl" : "none") << ")";
				return false;
			}
			BindWindowForGraphics(window);
			return true;
		};

		auto loadGL = [&]() {
			const int flag = LoadGLFunctionsForWindow(window);
			if (flag == 1) return true;
			if (flag < 1)
			{
				FURYE << "Failed to load gl functions.";
			}
			else
			{
				FURYE << "Failed to load " << flag - 1 << " gl functions.";
			}
			return false;
		};

		auto makeWindowInfo = [&]() {
			RHIWindowInfo info;
			info.NativeWindow = window.GetNativeWindowDesc();
			info.GLContext = window.GetGLContext();
			info.LogicalSize = window.GetSize();
			info.DrawableSize = window.GetDrawableSize();
			info.DisplayScale = window.GetDisplayScale();
			return info;
		};

		const WindowGraphicsApi initialApi = backend == RHIBackend::OPENGL
			? WindowGraphicsApi::OpenGL : WindowGraphicsApi::None;
		if (!createNativeWindow(initialApi)) return false;
		if (backend == RHIBackend::OPENGL && !loadGL()) return false;

		RHIWindowInfo rhiWindow = makeWindowInfo();
		const auto createAndProbe = [&](RHIBackend b) {
			if (RHI::CreateDevice(b, rhiWindow) == nullptr)
				return false;
			if (b != RHIBackend::OPENGL && std::getenv("FURY_FORCE_NONGL_FAILURE") != nullptr
				&& std::strcmp(std::getenv("FURY_FORCE_NONGL_FAILURE"), "1") == 0)
			{
				FURYW << "Forced non-GL device failure for OpenGL fallback validation";
				return false;
			}
			if (!RHI::ProbeActiveDevice(static_cast<int>(rhiWindow.DrawableSize.Width),
				static_cast<int>(rhiWindow.DrawableSize.Height)))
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
			ResetDummyTextures();
			if (!createNativeWindow(WindowGraphicsApi::OpenGL))
				return false;
			FURYI << "OpenGL fallback: native OpenGL window/context created";
			if (!loadGL()) return false;
			FURYI << "OpenGL fallback: GL functions reloaded";
			rhiWindow = makeWindowInfo();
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
#if !PLATFORM_EMSCRIPTEN
		StartSplash(window);
#endif
		return true;
	}

	void Engine::HandleEvent(const PlatformEvent &event, PlatformWindow &window)
	{
		auto &inputMgr = InputUtil::Instance();

		if ((event.Type == PlatformEventType::KeyPressed || event.Type == PlatformEventType::KeyReleased)
			&& !IsValidKey(event.KeyCode))
		{
			++s_DroppedUnknownKeys;
			return;
		}
		if ((event.Type == PlatformEventType::MouseButtonPressed || event.Type == PlatformEventType::MouseButtonReleased)
			&& !IsValidMouseButton(event.Button))
			return;

#ifdef _FURY_GUI_IMP_
		const bool consoleWasOpen = Gui::ConsoleOpen();
		if (Gui::HandleConsoleEvent(event))
		{
			if (consoleWasOpen != Gui::ConsoleOpen()) inputMgr->ResetTransientInputState();
			Gui::HandleEvent(event);
			return;
		}
#endif

		if ((event.Type == PlatformEventType::KeyPressed || event.Type == PlatformEventType::KeyReleased))
			(void)inputMgr->ApplyKeyEvent(event);
		if ((event.Type == PlatformEventType::MouseButtonPressed || event.Type == PlatformEventType::MouseButtonReleased))
			(void)inputMgr->ApplyMouseButtonEvent(event);
		(void)inputMgr->HandleFocusEvent(event, window);

		switch (event.Type)
		{
		case PlatformEventType::Closed:
			inputMgr->OnWindowClosed->Emit();
			break;
		case PlatformEventType::Resized:
		{
			int w = static_cast<int>(event.Size.Width);
			int h = static_cast<int>(event.Size.Height);
			inputMgr->m_WindowSize.first = w;
			inputMgr->m_WindowSize.second = h;
			inputMgr->OnWindowResized->Emit(std::move(w), std::move(h));
			if (h > 0 && Pipeline::Active != nullptr)
			{
				if (auto camNode = Pipeline::Active->GetCurrentCamera())
				{
					if (auto camera = camNode->GetComponent<Camera>())
						camera->SetAspect(static_cast<float>(w) / static_cast<float>(h));
				}
			}
			break;
		}
		case PlatformEventType::FocusLost:
		case PlatformEventType::FocusGained:
			break;
		case PlatformEventType::TextEntered:
		{
			size_t unicode = static_cast<size_t>(event.Unicode);
			inputMgr->OnTextEntered->Emit(std::move(unicode));
			break;
		}
		case PlatformEventType::KeyPressed:
		case PlatformEventType::KeyReleased:
			break;
		case PlatformEventType::MouseWheelScrolled:
		{
			const float delta = event.WheelY != 0.0f ? event.WheelY : event.WheelX;
			inputMgr->m_MouseWheel += delta;
			float emittedDelta = delta;
			int wx = event.Position.X;
			int wy = event.Position.Y;
			inputMgr->OnMouseWheel->Emit(std::move(emittedDelta), std::move(wx), std::move(wy));
			break;
		}
		case PlatformEventType::MouseButtonPressed:
		case PlatformEventType::MouseButtonReleased:
			break;
		case PlatformEventType::MouseMoved:
		{
			inputMgr->m_MousePosition = { event.Position.X, event.Position.Y };
			int mx = event.Position.X;
			int my = event.Position.Y;
			inputMgr->OnMouseMove->Emit(std::move(mx), std::move(my));
#if !PLATFORM_MACOS
			static int s_LastX = 0, s_LastY = 0;
			static bool s_WasGrabbed = false, s_SkipCenter = false;
			if (inputMgr->m_CursorGrabbed)
			{
				const WindowSize ws = window.GetSize();
				const int cx = static_cast<int>(ws.Width / 2);
				const int cy = static_cast<int>(ws.Height / 2);
				if (!s_WasGrabbed)
				{
					s_WasGrabbed = true;
					s_SkipCenter = false;
					s_LastX = event.Position.X;
					s_LastY = event.Position.Y;
				}
				if (s_SkipCenter && event.Position.X == cx && event.Position.Y == cy)
				{
					s_SkipCenter = false;
				}
				else
				{
					const int dx = event.Position.X - s_LastX;
					const int dy = event.Position.Y - s_LastY;
					const bool spike = std::abs(dx) > 150 || std::abs(dy) > 150;
					if (!spike)
					{
						s_LastX = event.Position.X;
						s_LastY = event.Position.Y;
						if (dx != 0 || dy != 0)
						{
							inputMgr->m_MouseDeltaAccum.first += dx;
							inputMgr->m_MouseDeltaAccum.second += dy;
						}
					}
					if (std::abs(event.Position.X - cx) > static_cast<int>(ws.Width) / 4 ||
						std::abs(event.Position.Y - cy) > static_cast<int>(ws.Height) / 4)
					{
						window.SetMouseCursorPosition({ cx, cy });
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
#endif
			break;
		}
		case PlatformEventType::MouseEntered:
			inputMgr->m_MouseInWindow = true;
			inputMgr->OnMouseEnter->Emit(true);
			break;
		case PlatformEventType::MouseLeft:
			inputMgr->m_MouseInWindow = false;
			inputMgr->OnMouseEnter->Emit(false);
			break;
		default:
			break;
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
#if !PLATFORM_EMSCRIPTEN
		s_Splash.Active.store(false, std::memory_order_release);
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
		ReleaseGameUIReplayResources();
		ReleaseRenderUtilResources();
		Texture::ReleaseTempories();
		RenderThread::Get().Stop();

#if !PLATFORM_EMSCRIPTEN
		ReleaseSplashResources();
#endif
		RHI::DestroyDevice();

		// GameUI shutdown lives in the launcher (main.cpp / Cli.cpp) so
		// RmlUi listener dtors run while the lua_State is still alive.
	}

	std::pair<int, int> Engine::GetGLVersion()
	{
		if (GRHIDevice == nullptr || GRHIDevice->GetBackend() != RHIBackend::OPENGL || !gl::HasGLContext())
			return { 0, 0 };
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

	static PlatformWindow *s_RunWindow = nullptr;

	void Engine::SetFpsCap(int fps)
	{
		if (s_RunWindow == nullptr) return;
		s_RunWindow->SetFramerateLimit(fps > 0 ? static_cast<unsigned int>(fps) : 0u);
	}

	void Engine::SetVsync(bool enabled)
	{
		if (s_RunWindow == nullptr) return;
		if (s_RunWindow != nullptr && s_RunWindow->GetGLContext() != nullptr)
			s_RunWindow->GetGLContext()->SetSwapInterval(enabled ? 1 : 0);
	}

	void Engine::SetResolution(int width, int height)
	{
		if (s_RunWindow == nullptr || width <= 0 || height <= 0) return;
		s_RunWindow->SetSize({ static_cast<unsigned int>(width), static_cast<unsigned int>(height) });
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

	void Engine::Run(PlatformWindow &window, const EngineCallbacks &cb)
	{
		Run(window, cb, EngineOptions{});
	}

	void Engine::Run(PlatformWindow &window, const EngineCallbacks &cb, const EngineOptions &opts)
	{
		if (!BeginRun(window, cb, opts)) return;
		while (s_RunState->window.IsOpen() && s_RunState->running)
			StepFrame();
		EndRun();
	}

	bool Engine::BeginRun(PlatformWindow &window, const EngineCallbacks &cb, const EngineOptions &opts)
	{
		AssetStreamingConfig streaming = opts.streaming;
		std::string streamingError;
		if (!ApplyAssetStreamingEnvironment(streaming, streamingError, &opts.streaming_cli_overrides) ||
			!streaming.Validate(streamingError))
		{
			FURYE << "Engine::Run: invalid streaming configuration: " << streamingError;
			return false;
		}
		AssetLoader::Get().Shutdown();
		AssetLoader::Get().Initialize(MakeAssetLoaderLimits(streaming),
			s_SingleThreadedServices ? AssetLoader::Mode::Inline : AssetLoader::Mode::Worker);

		// Device creation lives here (not in Initialize) so the script's
		// Engine.run { rhi = ... } option can win the resolution chain.
		if (!InitGraphics(window, opts.rhi))
		{
			FURYE << "Engine::Run: graphics initialization failed.";
			return false;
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

#if !PLATFORM_EMSCRIPTEN
		StartSplash(window);
#endif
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
#if PLATFORM_EMSCRIPTEN
		Gui::Initialize(&window, effectiveScale, effectiveFontScale);
#endif
		// Game UI (RmlUi) is active in every binary, editor or player.
		GameUI::Initialize(&window, effectiveScale);

		s_RunWindow = &window;
		InputUtil::Instance()->BindWindow(&window);
		JoyInputUtil::Instance()->BindWindow(&window);

		FURYD << "render thread: " << (renderThread ? "on" : "off");
		auto &renderThreadInst = RenderThread::Get();
		// One frame body, two schedulings: render thread when enabled,
		// inline on this thread when not.
#if !PLATFORM_EMSCRIPTEN
		PresentSplashOnOwnerThread(window);
#endif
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
#if !PLATFORM_EMSCRIPTEN
			const bool splashActive = s_Splash.Active.load(std::memory_order_acquire);
			const bool splashCover = splashActive
				&& (s_Splash.OnlyFrames < s_Splash.HoldFrames
					|| (packet.pipeline == nullptr && s_Splash.OnlyFrames < 120));
			if (splashCover)
			{
				DrawSplashBackbuffer(window.GetSize());
				++s_Splash.OnlyFrames;
			}
#endif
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
				if (window.GetGLContext() != nullptr)
					window.GetGLContext()->Present();
#if defined(FURY_UI_TEST_HOST)
				UiTestHost::PostSwap();
#endif
			}
#if !PLATFORM_EMSCRIPTEN
			if (splashActive && !splashCover)
				s_Splash.Active.store(false, std::memory_order_release);
#endif
			FURY_GPU_COLLECT();
			FURY_FRAME;
			AssetStreamingRuntime::DeactivateFrame();
		};
		renderThreadInst.SetExecutor(frameExecutor);
		if (renderThread)
			renderThreadInst.Start(window.GetGLContext(), frameExecutor);

#if PLATFORM_WINDOWS
		InstallResizeCursorHook(window);
#endif

		window.SetFramerateLimit(opts.max_fps < 0 ? 0u : static_cast<unsigned int>(opts.max_fps));
		FURYD << "framerate cap: " << opts.max_fps;
		FURYD << "gui_scale: " << opts.gui_scale << " (" << scaleSource << ")"
		      << ", effective: " << effectiveScale;
		FURYD << "gui_font_scale: " << opts.gui_font_scale
		      << ", effective: " << effectiveFontScale;
		FURYD << "system DPI: " << systemDpi;
		FURYD << "dpi_aware_override: " << opts.dpi_aware_override;

		s_RunState = std::make_unique<EngineRunState>(window, cb, opts);
		s_RunState->renderThread = renderThread;
		s_RunState->clock = std::chrono::steady_clock::now();
		return true;
	}

	bool Engine::StepFrame()
	{
		if (s_RunState == nullptr) return false;
		auto& state = *s_RunState;
		PlatformWindow& window = state.window;
		const EngineCallbacks& cb = state.callbacks;
		const EngineOptions& opts = state.options;
		auto& renderThreadInst = RenderThread::Get();
		const bool renderThread = state.renderThread;
		auto& clock = state.clock;
		auto& next_game_tick = state.nextGameTick;
		bool& running = state.running;
		int& frame_index = state.frameIndex;
		auto& seriesFrames = state.seriesFrames;
		unsigned int& seriesW = state.seriesW;
		unsigned int& seriesH = state.seriesH;
		if (!window.IsOpen() || !running) return false;

		const std::int32_t SKIP_TICKS = 1000 / 25;
		const int MAX_FRAMESKIP = 5;
		auto elapsedMilliseconds = [&clock]() {
			return static_cast<std::int32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now() - clock).count());
		};

		{
			renderThreadInst.BeginLoopFrame();

			// The scroll delta is per-frame, not latched.
			InputUtil::Instance()->ClearMouseWheel();

			PlatformEvent event;
			while (window.PollEvent(event))
			{
				if (event.Type == PlatformEventType::Closed)
				{
					running = false;
					break;
				}
				HandleEvent(event, window);
			}
			if (GRHIDevice != nullptr)
			{
				const WindowSize size = window.GetDrawableSize();
				renderThreadInst.EnqueueJob([size]() {
					if (GRHIDevice != nullptr) GRHIDevice->SetBackbufferSize(size);
				});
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
				while (elapsedMilliseconds() > next_game_tick && numLoops < MAX_FRAMESKIP && running)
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
				std::int32_t now_ms = elapsedMilliseconds();
				std::int32_t last_tick_ms = next_game_tick - SKIP_TICKS;
				float a = static_cast<float>(now_ms - last_tick_ms) / static_cast<float>(SKIP_TICKS);
				if (a < 0.0f) a = 0.0f;
				else if (a >= 1.0f) a = 0.999999f;
				s_FixedTickAlpha = a;
			}

			std::int32_t elapsed = elapsedMilliseconds();
			next_game_tick -= elapsed;

			// Wall-clock dt (real seconds since last frame). The fixed-tick
			// loop above uses `clock` directly; we restart it here AFTER
			// reading the elapsed-ms slice so the next iteration's
			// `clock.getElapsedTime()` measures from this point. Scripts
			// can sum dt across frames to get true elapsed seconds.
			const auto frameNow = std::chrono::steady_clock::now();
			float dt = std::chrono::duration<float>(frameNow - clock).count();
			clock = frameNow;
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
						Pipeline::Active->UpdateShadowTextureCache(frameResult.shadowTextures, frameResult.shadowTiles);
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
				if (std::getenv("FURY_WEBGPU_STATS") != nullptr)
				{
					const auto metrics = RenderMetrics::GetSnapshot();
					FURYI << "WebGPU frame stats: game_ms=" << metrics.gameFrameSeconds * 1000.0
						<< " render_cpu_ms=" << metrics.renderCpuMilliseconds;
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
		return running && window.IsOpen();
	}

	bool Engine::IsRunActive()
	{
		return s_RunState != nullptr;
	}

	void Engine::EndRun()
	{
#if !PLATFORM_EMSCRIPTEN
		s_Splash.Active.store(false, std::memory_order_release);
#endif
		if (s_RunState == nullptr) return;
		auto state = std::move(s_RunState);
		if (state->renderThread)
			RenderThread::Get().Stop();
		if (state->callbacks.OnShutdown) state->callbacks.OnShutdown();
	}
}
