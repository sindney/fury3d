// fury — engine launcher AND CLI.
//
// Routing in main():
//   - If argv[1] is `render-mesh`, run the headless mesh-render CLI
//     (loads a scene, renders one mesh to a PNG, exits). Needs a
//     GL context so it goes through the launcher's window path.
//     The implementation lives in Cli::RenderMesh; main() just sets
//     up the GL context + engine and delegates.
//   - If argv[1] is a known headless CLI subcommand token (`convert`,
//     `info`, `help`, `--help`, `-h`, `version`, `--version`,
//     `exec`), dispatch to fury::Cli::Run. The headless CLI skips
//     native window creation, engine initialization, and the Lua VM
//     for non-exec subcommands — it's pure C++ asset workflows.
//   - Otherwise, treat argv[1] (or "Editor.lua" if no arg) as a Lua
//     script path. Open a window, initialize the engine, hand control
//     to the script's Engine.run() call, then shut down cleanly.
//
// Runtime flags (not subcommands) that the launcher path recognizes:
//   --screenshot <path>         capture a PNG of the rendered scene
//   --screenshot-frame <N>      configure the frame index for capture
//   --rhi=<backend>             render backend: opengl, vulkan, metal
//   --window=<backend>          window backend: sfml, sdl
// These are stripped from argv before the Lua `arg` table is built, so user
// scripts never see them.
//
// See docs/CLI.md for the CLI surface; docs/LUA.md for the Lua surface.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <sol/sol.hpp>

#include <Fury/AssetBackend.h>
#include <Fury/Cli.h>
#include <Fury/ConsoleManager.h>
#include <Fury/Editor/Editor.h>
#if defined(FURY_UI_TEST_HOST)
#include <Fury/Editor/UiTestHost.h>
#endif
#include <Fury/FileUtil.h>
#include <Fury/GameUI.h>
#include <Fury/Fury.h>
#include <Fury/GLLoader.h>
#include <Fury/Gui.h>
#include <Fury/InputUtil.h>
#include <Fury/Log.h>
#include <Fury/LuaBindings.h>
#include <Fury/PhysicsWorld.h>
#include <Fury/Platform/PlatformWindow.h>
#if FURY_WINDOW_BACKEND_SDL
#include <Fury/Platform/SDLPlatformWindow.h>
#endif
#include <Fury/RenderThread.h>
#include <Fury/RHI/RHIBackend.h>
#if FURY_RHI_WEBGPU
#include <Fury/RHI/WebGPU/WebGPUSpike.h>
#include <Fury/RHI/WebGPU/RHIWebGPUDevice.h>
#endif
#include <Fury/Scene.h>

#include "RuntimeApplication.h"

#undef near
#undef far
#undef max
#undef LoadString
#undef LoadImage

#if PLATFORM_WINDOWS
#include <windows.h>
// Last-resort crash handler: Log<0> may or may not be live (it isn't on
// startup crashes, and is torn down during static destruction), so mirror
// the dump to stderr unconditionally and to the engine log when available.
static LONG WINAPI DumpHandler(EXCEPTION_POINTERS *ep) {
	auto writeHeader = [](FILE *f, EXCEPTION_POINTERS *ep) {
		fprintf(f, "Exception 0x%lx at 0x%p\n", ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress);
		fprintf(f, "RIP=0x%llx RSP=0x%llx RBP=0x%llx\n",
			(unsigned long long)ep->ContextRecord->Rip,
			(unsigned long long)ep->ContextRecord->Rsp,
			(unsigned long long)ep->ContextRecord->Rbp);
	};
	auto writeStack = [](FILE *f) {
		fprintf(f, "Stack (RtlCaptureStackBackTrace):\n");
		void *frames[40] = {};
		USHORT got = RtlCaptureStackBackTrace(0, 40, frames, NULL);
		for (USHORT i = 0; i < got; ++i) {
			DWORD64 a = (DWORD64)frames[i];
			if (!a) break;
			HMODULE m = NULL;
			GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				(LPCSTR)a, &m);
			DWORD64 off = m ? (a - (DWORD64)m) : 0;
			fprintf(f, "#%2u 0x%llx (mod+0x%llx)\n", i, a, off);
		}
	};

	// Engine log first -- gets the formatted [EROR] prefix and lands in
	// the log file too if Log<0> was set up with file output.
	if (fury::Log<0>::Instance())
	{
		FURYE << "Unhandled exception 0x" << std::hex << ep->ExceptionRecord->ExceptionCode
			<< " at 0x" << ep->ExceptionRecord->ExceptionAddress << std::dec;
		writeStack(stderr);
	}
	else
	{
		fprintf(stderr, "[EROR][DumpHandler] Unhandled exception: ");
		writeHeader(stderr, ep);
		writeStack(stderr);
	}

	// Plain-text dump alongside the binary for post-mortem symbol lookup.
	FILE *f = fopen("crash_trace.txt", "w");
	if (f)
	{
		writeHeader(f, ep);
		writeStack(f);
		fclose(f);
	}

	fflush(stdout); fflush(stderr);
	return EXCEPTION_EXECUTE_HANDLER;
}
#endif

namespace
{
	std::unique_ptr<fury::PlatformWindow> CreateEnvironmentPlatformWindow()
	{
		std::optional<std::string> environment;
		if (const char* value = std::getenv("FURY_WINDOW")) environment = value;
		const fury::WindowBackendSelection selection = fury::ResolveWindowBackend(std::nullopt, environment);
		if (!selection.Warning.empty()) std::cerr << "fury: " << selection.Warning << "\n";
		return fury::CreatePlatformWindow(selection.Backend);
	}

	bool CreateWindowNegotiated(fury::PlatformWindow& window, fury::WindowSize size,
		const char* title, bool decorated, fury::WindowGraphicsApi api = fury::WindowGraphicsApi::OpenGL)
	{
		fury::WindowCreateDesc desc;
		desc.Title = title;
		desc.Size = size;
		desc.GraphicsApi = api;
		desc.Decorated = decorated;
		desc.Resizable = decorated;
		return window.Create(desc);
	}

	fury::RHIWindowInfo MakeRHIWindowInfo(fury::PlatformWindow& window)
	{
		fury::RHIWindowInfo info;
		info.NativeWindow = window.GetNativeWindowDesc();
		info.GLContext = window.GetGLContext();
		info.LogicalSize = window.GetSize();
		info.DrawableSize = window.GetDrawableSize();
		info.DisplayScale = window.GetDisplayScale();
		return info;
	}

	// Walk argv[2..argc-1] and split out the launcher's runtime flags. The
	// flags are written into `out_options`; everything else is appended to
	// `out_filtered` in original order. Returns true on success; false (with
	// a message on stderr) if an option is malformed (missing value or out
	// of range), in which case main() returns 1.
	bool ParseLauncherFlags(int argc, char **argv,
		fury::LuaBindings::LauncherEngineOptions &out_options,
		std::vector<std::string> &out_filtered,
		std::vector<int> &out_filtered_indices)
	{
		for (int i = 2; i < argc; ++i)
		{
			const char *a = argv[i];
			if (std::strcmp(a, "--screenshot") == 0)
			{
				if (i + 1 >= argc)
				{
					std::cerr << "fury: --screenshot requires a path argument\n";
					return false;
				}
				out_options.screenshot_path = argv[++i];
				continue;
			}
			// "--screenshot-series path,N,interval": capture N frames every
			// `interval` frames (from --screenshot-frame) into one atlas PNG.
			if (std::strcmp(a, "--screenshot-series") == 0)
			{
				if (i + 1 >= argc)
				{
					std::cerr << "fury: --screenshot-series requires 'path,N,interval'\n";
					return false;
				}
				std::string spec = argv[++i];
				const auto c1 = spec.rfind(',');
				const auto c2 = c1 == std::string::npos ? c1 : spec.rfind(',', c1 - 1);
				if (c1 == std::string::npos || c2 == std::string::npos)
				{
					std::cerr << "fury: --screenshot-series wants 'path,N,interval' (got '"
						<< spec << "')\n";
					return false;
				}
				try
				{
					out_options.screenshot_series_path = spec.substr(0, c2);
					out_options.series_count = std::stoi(spec.substr(c2 + 1, c1 - c2 - 1));
					out_options.series_interval = std::stoi(spec.substr(c1 + 1));
				}
				catch (const std::exception &)
				{
					std::cerr << "fury: --screenshot-series N/interval must be integers (got '"
						<< spec << "')\n";
					return false;
				}
				if (out_options.series_count < 1 || out_options.series_count > 64 ||
					out_options.series_interval < 1)
				{
					std::cerr << "fury: --screenshot-series requires 1..64 frames and interval >= 1\n";
					return false;
				}
				continue;
			}
			if (std::strcmp(a, "--gpu-dump") == 0)
			{
				if (i + 1 >= argc)
				{
					std::cerr << "fury: --gpu-dump requires a directory argument\n";
					return false;
				}
				out_options.gpu_dump_dir = argv[++i];
				continue;
			}
			if (std::strcmp(a, "--gpu-dump-frame") == 0)
			{
				if (i + 1 >= argc)
				{
					std::cerr << "fury: --gpu-dump-frame requires an integer argument\n";
					return false;
				}
				const char *value = argv[++i];
				try
				{
					int n = std::stoi(value);
					if (n <= 0)
					{
						std::cerr << "fury: --gpu-dump-frame must be a positive integer (got "
							<< value << ")\n";
						return false;
					}
					if (n > 1000)
						n = 1000;
					out_options.gpu_dump_frame = n;
				}
				catch (const std::exception &)
				{
					std::cerr << "fury: --gpu-dump-frame must be an integer (got '"
						<< value << "')\n";
					return false;
				}
				continue;
			}
			if (std::strcmp(a, "--screenshot-frame") == 0)
			{
				if (i + 1 >= argc)
				{
					std::cerr << "fury: --screenshot-frame requires an integer argument\n";
					return false;
				}
				const char *value = argv[++i];
				try
				{
					int n = std::stoi(value);
					if (n <= 0)
					{
						std::cerr << "fury: --screenshot-frame must be a positive integer (got "
							<< value << ")\n";
						return false;
					}
					if (n > 1000)
					{
						std::cerr << "fury: --screenshot-frame clamped to 1000 (was " << n << ")\n";
						n = 1000;
					}
					out_options.screenshot_frame = n;
				}
				catch (const std::exception &)
				{
					std::cerr << "fury: --screenshot-frame must be an integer (got "
						<< value << ")\n";
					return false;
				}
				continue;
			}
			if (std::strcmp(a, "--auto-confirm") == 0)
			{
				// Auto-answer editor confirm dialogs (import unit-scale
				// prompt etc.) with the default selection — keeps headless
				// automation running without UI interaction.
				out_options.auto_confirm = true;
				continue;
			}
			if (std::strcmp(a, "--focus") == 0)
			{
				// Frame the camera on the opened scene's content after
				// load (whole-scene bounds) — keeps headless screenshots
				// consistently framed regardless of scene scale.
				out_options.auto_focus = true;
				continue;
			}
			if (std::strncmp(a, "--streaming", 11) == 0)
			{
				const char* body = a + 2;
				const char* equals = std::strchr(body, '=');
				std::string name = equals ? std::string(body, equals - body) : std::string(body);
				const char* value = equals ? equals + 1 : (i + 1 < argc ? argv[++i] : nullptr);
				if (value == nullptr)
				{
					std::cerr << "fury: --" << name << " requires a value\n";
					return false;
				}
				std::replace(name.begin(), name.end(), '-', '_');
				std::string error;
				if (!fury::SetAssetStreamingOption(out_options.streaming, name, value, error))
				{
					std::cerr << "fury: " << error << "\n";
					return false;
				}
				out_options.streaming_overrides.insert(name);
				continue;
			}
			if (std::strcmp(a, "--render-thread") == 0
				|| std::strncmp(a, "--render-thread=", 16) == 0)
			{
				// Accepts "--render-thread 0|1" and "--render-thread=0|1".
				const char *value = nullptr;
				if (a[15] == '=')
					value = a + 16;
				else if (i + 1 < argc)
					value = argv[++i];
				if (value == nullptr || (value[0] != '0' && value[0] != '1') || value[1] != '\0')
				{
					std::cerr << "fury: --render-thread requires 0 or 1\n";
					return false;
				}
				out_options.render_thread = value[0] - '0';
				continue;
			}
			if (std::strcmp(a, "--log-level") == 0
				|| std::strncmp(a, "--log-level=", 12) == 0)
			{
				// Accepts "--log-level EROR|WARN|INFO|DBUG" and "--log-level=...".
				const char *value = nullptr;
				if (a[11] == '=')
					value = a + 12;
				else if (i + 1 < argc)
					value = argv[++i];
				if (value == nullptr)
				{
					std::cerr << "fury: --log-level requires one of EROR|WARN|INFO|DBUG\n";
					return false;
				}
				int level = fury::ParseLogLevel(value);
				if (level < 0)
				{
					std::cerr << "fury: --log-level must be one of EROR|WARN|INFO|DBUG (got '"
						<< value << "')\n";
					return false;
				}
				out_options.log_level = level;
				continue;
			}
			if (std::strcmp(a, "--rhi") == 0 || std::strncmp(a, "--rhi=", 6) == 0)
			{
				// Accepts "--rhi <name>" and "--rhi=<name>".
				const char *value = nullptr;
				if (a[5] == '=')
					value = a + 6;
				else if (i + 1 < argc)
					value = argv[++i];
				if (value == nullptr || value[0] == '\0')
				{
					std::cerr << "fury: --rhi requires a backend name (opengl, vulkan, metal)\n";
					return false;
				}
				out_options.rhi = value;
				continue;
			}
			if (std::strcmp(a, "--window") == 0 || std::strncmp(a, "--window=", 9) == 0)
			{
				const char *value = nullptr;
				if (a[8] == '=')
					value = a + 9;
				else if (i + 1 < argc)
					value = argv[++i];
				if (value == nullptr || value[0] == '\0')
				{
					std::cerr << "fury: --window requires a backend name (sfml, sdl)\n";
					return false;
				}
				out_options.window = value;
				continue;
			}
#if defined(FURY_UI_TEST_HOST)
			// UI automation flags (furye-ui-tests only); stripped here so
			// they never reach the Lua `arg` table.
			if (fury::UiTestHost::ConsumeLauncherArg(argc, argv, i))
				continue;
#endif
			out_filtered.push_back(a);
			out_filtered_indices.push_back(i);
		}
		return true;
	}
}

int main(int argc, char *argv[])
{
#if PLATFORM_WINDOWS
	SetUnhandledExceptionFilter(DumpHandler);
#endif
#if defined(FURY_HEADLESS_CLI) && FURY_HEADLESS_CLI
	// `furye-cli render-mesh` needs a GL context, so set up the window + engine here
	// and delegate to Cli::RenderMesh. Headless-by-default, windowed on demand.
	if (argc >= 2 && std::strcmp(argv[1], "render-mesh") == 0) {
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-render-mesh", false)) {
			std::cerr << "fury render-mesh: window creation failed\n";
			return 1;
		}
		int rc = 1;
		// Headless capture tools always run OpenGL, ignoring any selection.
		fury::RHI::SetCommandLineBackend("opengl");
		if (fury::Engine::Initialize(*window, 2, fury::LogLevel::DBUG,
				fury::FileUtil::GetAbsPath("Log.txt").c_str())
			&& fury::Engine::InitGraphics(*window, "")) {
			rc = fury::Cli::RenderMesh(argc, argv);
			fury::Engine::Shutdown();
		} else {
			std::cerr << "fury render-mesh: Engine::Initialize failed\n";
		}
		return rc;
	}

	// `furye-cli gui` follows the same pattern (hidden window for the `shot`
	// subcommand; tree/inspect/event are DOM-only and never touch GL).
	if (argc >= 2 && std::strcmp(argv[1], "gui") == 0) {
		fury::WindowSize size{ 1280, 720 };
		for (int i = 2; i + 1 < argc; ++i) {
			if (std::strcmp(argv[i], "--size") == 0) {
				unsigned w = 0, h = 0;
				if (std::sscanf(argv[i + 1], "%ux%u", &w, &h) == 2 && w > 0 && h > 0)
					size = { w, h };
				break;
			}
		}
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, size,
				"Fury3d-gui", false)) {
			std::cerr << "furye-cli gui: window creation failed\n";
			return 1;
		}
		int rc = 1;
		// Headless capture tools always run OpenGL, ignoring any selection.
		fury::RHI::SetCommandLineBackend("opengl");
		if (fury::Engine::Initialize(*window, 2, fury::LogLevel::DBUG,
				fury::FileUtil::GetAbsPath("Log.txt").c_str())
			&& fury::Engine::InitGraphics(*window, "")) {
			rc = fury::Cli::Gui(argc, argv, *window);
			fury::Engine::Shutdown();
		} else {
			std::cerr << "furye-cli gui: Engine::Initialize failed\n";
		}
		return rc;
	}
#endif
#if FURY_RHI_WEBGPU
	if (argc >= 2 && std::strcmp(argv[1], "webgpu-spike") == 0) {
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-webgpu-spike", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury webgpu-spike: window creation failed\n";
			return 1;
		}
		return fury::RunWebGPUSpike(*window);
	}
	if (argc >= 3 && std::strcmp(argv[1], "webgpu-binding-spike") == 0) {
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 64, 64 },
				"Fury3d-webgpu-binding-spike", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury webgpu-binding-spike: window creation failed\n";
			return 1;
		}
		return fury::RunWebGPUBindingSpike(*window, argv[2]);
	}
	if (argc >= 2 && std::strcmp(argv[1], "webgpu-device-smoke") == 0) {
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-webgpu-device-smoke", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury webgpu-device-smoke: window creation failed\n";
			return 1;
		}
		return fury::RunWebGPUDeviceSmoke(*window);
	}
	if (argc >= 2 && std::strcmp(argv[1], "webgpu-shader-smoke") == 0) {
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-webgpu-shader-smoke", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury webgpu-shader-smoke: window creation failed\n";
			return 1;
		}
		return fury::RunWebGPUShaderSmoke(*window);
	}
	if (argc >= 2 && std::strcmp(argv[1], "webgpu-resource-smoke") == 0) {
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-webgpu-resource-smoke", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury webgpu-resource-smoke: window creation failed\n";
			return 1;
		}
		return fury::RunWebGPUResourceSmoke(*window);
	}
	if (argc >= 2 && std::strcmp(argv[1], "webgpu-draw-smoke") == 0) {
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 64, 64 },
				"Fury3d-webgpu-draw-smoke", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury webgpu-draw-smoke: window creation failed\n";
			return 1;
		}
		return fury::RunWebGPUDrawSmoke(*window);
	}
#endif
	// `fury sh9-smoke [opengl|vulkan|metal]`: shared SH CPU/GPU golden vectors.
	if (argc >= 2 && std::strcmp(argv[1], "sh9-smoke") == 0) {
		fury::RHIBackend backend = fury::RHIBackend::OPENGL;
		if (argc >= 3 && !fury::RHI::BackendFromString(argv[2], backend)) {
			std::cerr << "fury sh9-smoke: unknown backend '" << argv[2] << "'\n";
			return 1;
		}
		fury::RHI::SetCommandLineBackend(fury::RHI::BackendToString(backend));
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-sh9-smoke", false,
			backend == fury::RHIBackend::OPENGL ? fury::WindowGraphicsApi::OpenGL : fury::WindowGraphicsApi::None)) {
			std::cerr << "fury sh9-smoke: window creation failed\n";
			return 1;
		}
		fury::ThreadUtil::Initialize(0);
		fury::ThreadUtil::Instance()->SetMainThread();
		fury::InputUtil::Initialize(256, 256);
		fury::Log<0>::Initialize(fury::LogLevel::WARN, nullptr, true,
			fury::Formatter::Simple, false);
		fury::RHIWindowInfo info;
		info = MakeRHIWindowInfo(*window);
		info.Vsync = false;
		if (backend == fury::RHIBackend::OPENGL && gl::LoadGLFunctions() != 1) {
			std::cerr << "fury sh9-smoke: GL function load failed\n";
			return 1;
		}
		fury::RHIDevice *device = fury::RHI::CreateDevice(backend, info);
		const int rc = device ? fury::RHI::ProbeSH9Golden() : 1;
		fury::RHI::DestroyDevice();
		return rc;
	}


	// `fury probe-volume-smoke [opengl|vulkan|metal]`: probe interpolation goldens.
	if (argc >= 2 && std::strcmp(argv[1], "probe-volume-smoke") == 0) {
		fury::RHIBackend backend = fury::RHIBackend::OPENGL;
		if (argc >= 3 && !fury::RHI::BackendFromString(argv[2], backend)) {
			std::cerr << "fury probe-volume-smoke: unknown backend '" << argv[2] << "'\n";
			return 1;
		}
		fury::RHI::SetCommandLineBackend(fury::RHI::BackendToString(backend));
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-probe-volume-smoke", false,
			backend == fury::RHIBackend::OPENGL ? fury::WindowGraphicsApi::OpenGL : fury::WindowGraphicsApi::None)) {
			std::cerr << "fury probe-volume-smoke: window creation failed\n";
			return 1;
		}
		fury::ThreadUtil::Initialize(0);
		fury::ThreadUtil::Instance()->SetMainThread();
		fury::InputUtil::Initialize(256, 256);
		fury::Log<0>::Initialize(fury::LogLevel::WARN, nullptr, true,
			fury::Formatter::Simple, false);
		fury::RHIWindowInfo info;
		info = MakeRHIWindowInfo(*window);
		info.Vsync = false;
		if (backend == fury::RHIBackend::OPENGL && gl::LoadGLFunctions() != 1) {
			std::cerr << "fury probe-volume-smoke: GL function load failed\n";
			return 1;
		}
		fury::RHIDevice *device = fury::RHI::CreateDevice(backend, info);
		const int rc = device ? fury::RHI::ProbeVolumeSamplingGolden() : 1;
		fury::RHI::DestroyDevice();
		return rc;
	}

	// `fury shadow-tile-smoke [opengl|vulkan|metal|webgpu] [viewport|clear|gutter|all]`:
	// shadow-atlas tile mapping, tile clear, and gutter gates.
	if (argc >= 2 && std::strcmp(argv[1], "shadow-tile-smoke") == 0) {
		fury::RHIBackend backend = fury::RHIBackend::OPENGL;
		if (argc >= 3 && !fury::RHI::BackendFromString(argv[2], backend)) {
			std::cerr << "fury shadow-tile-smoke: unknown backend '" << argv[2] << "'\n";
			return 1;
		}
		const std::string stage = argc >= 4 ? argv[3] : "all";
		if (stage != "all" && stage != "viewport" && stage != "clear" && stage != "gutter") {
			std::cerr << "fury shadow-tile-smoke: unknown stage '" << stage << "'\n";
			return 1;
		}
		if (!fury::RHI::IsBackendSupported(backend)) {
			std::cerr << "fury shadow-tile-smoke: backend '" << fury::RHI::BackendToString(backend)
				<< "' is not available in this build\n";
			return 1;
		}
		fury::RHI::SetCommandLineBackend(fury::RHI::BackendToString(backend));
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-shadow-tile-smoke", false,
			backend == fury::RHIBackend::OPENGL ? fury::WindowGraphicsApi::OpenGL : fury::WindowGraphicsApi::None)) {
			std::cerr << "fury shadow-tile-smoke: window creation failed\n";
			return 1;
		}
		fury::ThreadUtil::Initialize(0);
		fury::ThreadUtil::Instance()->SetMainThread();
		fury::InputUtil::Initialize(256, 256);
		fury::Log<0>::Initialize(fury::LogLevel::INFO, nullptr, true,
			fury::Formatter::Simple, false);
		fury::RHIWindowInfo info;
		info = MakeRHIWindowInfo(*window);
		info.Vsync = false;
		if (backend == fury::RHIBackend::OPENGL && gl::LoadGLFunctions() != 1) {
			std::cerr << "fury shadow-tile-smoke: GL function load failed\n";
			return 1;
		}
		fury::RHIDevice *device = fury::RHI::CreateDevice(backend, info);
		int rc = 1;
		if (device != nullptr) {
			rc = 0;
			if (rc == 0 && (stage == "all" || stage == "viewport"))
				rc = fury::RHI::ProbeShadowTileViewport();
			if (rc == 0 && (stage == "all" || stage == "clear"))
				rc = fury::RHI::ProbeShadowTileClear();
			if (rc == 0 && (stage == "all" || stage == "gutter"))
				rc = fury::RHI::ProbeShadowTileGutter();
		}
		fury::RHI::DestroyDevice();
		return rc;
	}

	// `fury vulkan-indirect-smoke`: focused GPU indirect and base-instance check.
	if (argc >= 2 && std::strcmp(argv[1], "vulkan-indirect-smoke") == 0) {
		fury::RHI::SetCommandLineBackend("vulkan");
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-vk-indirect-smoke", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury vulkan-indirect-smoke: window creation failed\n";
			return 1;
		}
		fury::ThreadUtil::Initialize(0);
		fury::ThreadUtil::Instance()->SetMainThread();
		fury::Log<0>::Initialize(fury::LogLevel::WARN, nullptr, true,
			fury::Formatter::Simple, false);
		fury::RHIWindowInfo info;
		info = MakeRHIWindowInfo(*window);
		info.Vsync = false;
		fury::RHIDevice *device = fury::RHI::CreateDevice(fury::RHIBackend::VULKAN, info);
		const int rc = device ? fury::RHI::ProbeIndexedIndirectSmoke() : 1;
		fury::RHI::DestroyDevice();
		return rc;
	}

	// `fury d3d12-indirect-smoke`: focused GPU conversion, count, and root-ID check.
	if (argc >= 2 && std::strcmp(argv[1], "d3d12-indirect-smoke") == 0) {
		fury::RHI::SetCommandLineBackend("d3d12");
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-d3d12-indirect-smoke", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury d3d12-indirect-smoke: window creation failed\n";
			return 1;
		}
		fury::ThreadUtil::Initialize(0);
		fury::ThreadUtil::Instance()->SetMainThread();
		fury::InputUtil::Initialize(256, 256);
		fury::Log<0>::Initialize(fury::LogLevel::WARN, nullptr, true,
			fury::Formatter::Simple, false);
		fury::RHIWindowInfo info;
		info = MakeRHIWindowInfo(*window);
		info.Vsync = false;
		fury::RHIDevice *device = fury::RHI::CreateDevice(fury::RHIBackend::D3D12, info);
		const int rc = device ? fury::RHI::ProbeIndexedIndirectSmoke() : 1;
		fury::RHI::DestroyDevice();
		return rc;
	}

	// `fury metal-indirect-smoke`: focused GPU ICB and base-instance check.
	if (argc >= 2 && std::strcmp(argv[1], "metal-indirect-smoke") == 0) {
		fury::RHI::SetCommandLineBackend("metal");
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-metal-indirect-smoke", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury metal-indirect-smoke: window creation failed\n";
			return 1;
		}
		fury::ThreadUtil::Initialize(0);
		fury::ThreadUtil::Instance()->SetMainThread();
		fury::InputUtil::Initialize(256, 256);
		fury::Log<0>::Initialize(fury::LogLevel::WARN, nullptr, true,
			fury::Formatter::Simple, false);
		fury::RHIWindowInfo info;
		info = MakeRHIWindowInfo(*window);
		info.Vsync = false;
		fury::RHIDevice *device = fury::RHI::CreateDevice(fury::RHIBackend::METAL, info);
		const int rc = device ? fury::RHI::ProbeIndexedIndirectSmoke() : 1;
		fury::RHI::DestroyDevice();
		return rc;
	}

	// `fury vulkan-visibility-smoke`: packed or 32-bit compatibility check.
	if (argc >= 2 && std::strcmp(argv[1], "vulkan-visibility-smoke") == 0) {
		fury::RHI::SetCommandLineBackend("vulkan");
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-vk-visibility-smoke", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury vulkan-visibility-smoke: window creation failed\n";
			return 1;
		}
		fury::ThreadUtil::Initialize(0);
		fury::ThreadUtil::Instance()->SetMainThread();
		fury::Log<0>::Initialize(fury::LogLevel::WARN, nullptr, true,
			fury::Formatter::Simple, false);
		fury::RHIWindowInfo info;
		info = MakeRHIWindowInfo(*window);
		info.Vsync = false;
		fury::RHIDevice *device = fury::RHI::CreateDevice(fury::RHIBackend::VULKAN, info);
		const int rc = device ? fury::RHI::ProbeVisibilitySmoke() : 1;
		fury::RHI::DestroyDevice();
		return rc;
	}

	// `fury metal-visibility-smoke`: native 64-bit atomic and resolve check.
	if (argc >= 2 && std::strcmp(argv[1], "metal-visibility-smoke") == 0) {
		fury::RHI::SetCommandLineBackend("metal");
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-metal-visibility-smoke", false, fury::WindowGraphicsApi::None)) {
			std::cerr << "fury metal-visibility-smoke: window creation failed\n";
			return 1;
		}
		fury::ThreadUtil::Initialize(0);
		fury::ThreadUtil::Instance()->SetMainThread();
		fury::InputUtil::Initialize(256, 256);
		fury::Log<0>::Initialize(fury::LogLevel::WARN, nullptr, true,
			fury::Formatter::Simple, false);
		fury::RHIWindowInfo info;
		info = MakeRHIWindowInfo(*window);
		info.Vsync = false;
		fury::RHIDevice *device = fury::RHI::CreateDevice(fury::RHIBackend::METAL, info);
		const int rc = device ? fury::RHI::ProbeVisibilitySmoke() : 1;
		fury::RHI::DestroyDevice();
		return rc;
	}

#if FURY_WINDOW_BACKEND_SDL
	if (argc >= 2 && std::strcmp(argv[1], "sdl-input-smoke") == 0)
		return fury::RunSDLInputSmokeTest();
#endif

	// `fury render-thread-smoke [N]`: standalone render-thread context-handoff
	// check. Render thread clears+swaps N frames with a center-pixel readback
	// assert per frame; main thread pumps events. No engine init.
	if (argc >= 2 && std::strcmp(argv[1], "render-thread-smoke") == 0) {
		int frames = 120;
		if (argc >= 3) {
			frames = std::atoi(argv[2]);
			if (frames < 1) frames = 1;
			if (frames > 100000) frames = 100000;
		}
		auto window = CreateEnvironmentPlatformWindow();
		if (!CreateWindowNegotiated(*window, fury::WindowSize{ 256, 256 },
				"Fury3d-rt-smoke", false)) {
			std::cerr << "fury render-thread-smoke: window creation failed\n";
			return 1;
		}
		if (gl::LoadGLFunctions() != 1) {
			std::cerr << "fury render-thread-smoke: GL function load failed\n";
			return 1;
		}
		return fury::RenderThread::RunSmokeTest(*window, frames);
	}

	// Fast-path: if argv[1] looks like a CLI subcommand, take the offline
	// path. No window, no engine, no Lua. Exit code from Cli::Run propagates.
	if (argc >= 2 && fury::Cli::LooksLikeSubcommand(argv[1]))
		return fury::Cli::Run(argc, argv);

#if defined(FURY_HEADLESS_CLI) && FURY_HEADLESS_CLI
	// furye-cli never falls through to the Lua launcher: unknown input is a
	// user error, no-args prints help.
	if (argc < 2)
	{
		char arg0[] = "furye-cli", arg1[] = "--help";
		char* help_argv[] = { arg0, arg1 };
		return fury::Cli::Run(2, help_argv);
	}
	std::cerr << "furye-cli: unknown subcommand '" << argv[1] << "' (see --help)\n";
	return 1;
#endif

	// Pak flows (fury only; the editor works on loose files):
	//   fury game.pak                 -> mount, play the pak's boot scene
	//   fury scene.bin / fury Player.lua scene.bin with sibling scene.pak
	//                                -> mount, asset reads resolve from pak
	std::string pak_boot_key;
#if !defined(FURY_HEADLESS_CLI) && !WITH_EDITOR
	if (argc >= 2)
	{
		// Silent probes only: this block runs before Engine::Initialize, so
		// the Log singleton does not exist yet and FileUtil::FileExist would
		// crash on its error log for missing files.
		auto file_exists_quiet = [](const std::string& p) {
			std::ifstream f(p);
			return f.good();
		};
		auto ends_icase = [](const std::string& s, const char* suf) {
			const size_t n = std::strlen(suf);
			if (s.size() < n) return false;
			for (size_t i = 0; i < n; ++i)
				if (std::tolower((unsigned char)s[s.size() - n + i]) != suf[i]) return false;
			return true;
		};

		std::string arg1 = argv[1];
		if (ends_icase(arg1, ".pak") && file_exists_quiet(arg1))
		{
			std::string err;
			if (!fury::AssetBackend::MountPak(arg1, err))
			{
				std::cerr << "fury: failed to mount " << arg1 << ": " << err << "\n";
				return 1;
			}
			pak_boot_key = fury::AssetBackend::MountedBootEntry();
			if (pak_boot_key.empty())
			{
				std::cerr << "fury: " << arg1 << " has no boot entry\n";
				return 1;
			}
		}
		else
		{
			for (int i = 1; i < argc && i <= 2; ++i)
			{
				std::string a = argv[i];
				size_t stem = 0;
				if (ends_icase(a, ".json")) stem = 5;
				else if (ends_icase(a, ".bin")) stem = 4;
				else continue;
				if (!file_exists_quiet(a)) continue;
				std::string sibling = a.substr(0, a.size() - stem) + ".pak";
				if (!file_exists_quiet(sibling)) continue;
				std::string err;
				if (fury::AssetBackend::MountPak(sibling, err))
					std::cout << "fury: mounted sibling pak " << sibling << "\n";
				else
					std::cerr << "fury: sibling pak " << sibling << " failed to mount: " << err << "\n";
				break;
			}
		}
	}
#endif

	// Strip launcher-only flags (--screenshot, --screenshot-frame) before
	// the rest of argv flows on to the Lua `arg` table.
	fury::LuaBindings::LauncherEngineOptions launcher_options;
	std::vector<std::string> filtered_args;
	std::vector<int> filtered_arg_indices;

	// A bare `--rhi=<backend>` at argv[1] is a launcher flag, not a script
	// path: the default launcher script runs with the backend selected.
	bool arg1_is_launcher = false;
	if (argc > 1 && std::strncmp(argv[1], "--rhi=", 6) == 0)
	{
		if (argv[1][6] == '\0')
		{
			std::cerr << "fury: --rhi requires a backend name (opengl, vulkan, metal)\n";
			return 1;
		}
		launcher_options.rhi = argv[1] + 6;
		arg1_is_launcher = true;
	}
	if (argc > 1 && std::strncmp(argv[1], "--window=", 9) == 0)
	{
		if (argv[1][9] == '\0')
		{
			std::cerr << "fury: --window requires a backend name (sfml, sdl)\n";
			return 1;
		}
		launcher_options.window = argv[1] + 9;
		arg1_is_launcher = true;
	}

	if (!ParseLauncherFlags(argc, argv, launcher_options, filtered_args, filtered_arg_indices))
		return 1;

#if WITH_EDITOR
	// Restart-in-place relaunches with the original arguments and the
	// open scene as the first positional argument.
	fury::Editor::SetLaunchArguments(std::vector<std::string>(argv + 1, argv + argc),
		filtered_arg_indices.empty() ? -1 : filtered_arg_indices.front() - 1);
#endif

	// Otherwise: existing Lua launcher behavior.
	fury::WindowSize window_size{ 1280, 720 };
	fury::PlatformPoint window_pos{ -1, -1 };
#if defined(FURY_UI_TEST_HOST)
	// Isolated run: point the editor's early manual ini readers at the
	// artifact dir BEFORE GetPersistedWindowSize scans them, so user
	// settings never shape (or get touched by) a run.
	if (fury::UiTestHost::Active())
		fury::Editor::SetPersistedIniPath(fury::UiTestHost::IniOverridePath());
#endif
	int pw = 0, ph = 0, px2 = 0, py2 = 0;
	if (fury::Editor::GetPersistedWindowSize(pw, ph, px2, py2))
	{
		window_size.Width = static_cast<unsigned int>(pw);
		window_size.Height = static_cast<unsigned int>(ph);
		window_pos.X = px2;
		window_pos.Y = py2;
	}
#if defined(FURY_UI_TEST_HOST)
	if (fury::UiTestHost::Active())
	{
		unsigned int fw = window_size.Width, fh = window_size.Height;
		fury::UiTestHost::ApplyWindowConstraints(fw, fh);
		window_size.Width = fw;
		window_size.Height = fh;
		window_pos = { -1, -1 };
	}
#endif

	std::optional<std::string> requestedWindow;
	if (!launcher_options.window.empty()) requestedWindow = launcher_options.window;
	std::optional<std::string> environmentWindow;
	if (const char* value = std::getenv("FURY_WINDOW")) environmentWindow = value;
	const fury::WindowBackendSelection windowSelection = fury::ResolveWindowBackend(requestedWindow, environmentWindow);
	if (!windowSelection.Warning.empty()) std::cerr << "fury: " << windowSelection.Warning << "\n";
	auto window = fury::CreatePlatformWindow(windowSelection.Backend);
	if (window == nullptr)
	{
		std::cerr << "fury: window backend creation failed" << std::endl;
		return 1;
	}
	fury::WindowCreateDesc windowDesc;
	windowDesc.Title = "Fury3d";
	windowDesc.Size = window_size;
	windowDesc.GraphicsApi = fury::WindowGraphicsApi::OpenGL;
	if (window_pos.X >= 0 && window_pos.Y >= 0)
	{
		windowDesc.Position = window_pos;
		windowDesc.HasPosition = true;
	}
	window->Configure(windowDesc);
	std::cout << "fury: window backend " << window->GetBackendName() << "\n";

	if (!fury::Engine::Initialize(*window, 2,
#if defined(NDEBUG) && !defined(_DEBUG)
		fury::LogLevel::WARN,
#else
		fury::LogLevel::DBUG,
#endif
		fury::FileUtil::GetAbsPath("Log.txt").c_str()))
	{
		std::cerr << "Engine::Initialize failed" << std::endl;
		return 1;
	}

	// CLI --log-level always wins over the build-config default. The script
	// may still change it later via Log.SetLevel().
	if (launcher_options.log_level >= 0)
		fury::Log<0>::Instance()->SetLevel(static_cast<fury::LogLevel>(launcher_options.log_level));

#if WITH_EDITOR
	// A scene passed on the command line decides its startup-read-only
	// settings before device creation.
	if (!filtered_args.empty())
	{
		// Same resolution as Editor.lua's resolve_startup_scene.
		const std::string argument = filtered_args.front();
		std::string scene;
		for (const char *prefix : { "", "Projects/", "Resource/Scene/" })
		{
			const std::string candidate = fury::FileUtil::GetAbsPath(prefix + argument);
			if (!fury::FileUtil::FileExist(candidate)) continue;
			scene = candidate;
			break;
		}
		if (!scene.empty())
		{
			for (const auto &pair : fury::Scene::ReadConfigFile(scene))
			{
				auto entry = fury::ConsoleManager::Instance().Find(pair.first);
				if (!entry || !fury::HasConsoleFlag(entry->Descriptor().flags, fury::ConsoleFlags::StartupReadOnly))
					continue;
				fury::ConsoleResult result = fury::ConsoleManager::Instance().Set(pair.first, pair.second, fury::ConsoleSetBy::Scene);
				if (result.status != fury::ConsoleStatus::Success)
					FURYW << "startup scene config: " << result.text;
			}
		}
	}
	fury::Editor::LoadStartupCVars();
#endif

	// Play-mode gate: the plain runtime simulates physics; the editor never
	// does (it launches a fury child process for play sessions instead).
#if !WITH_EDITOR
	fury::PhysicsWorld::Instance()->SetSimulationEnabled(true);
#endif

	int exit_code = 0;
	fury::RuntimeApplication application(launcher_options, *window);
	sol::state& lua = application.Lua();
	{
		const std::string script_path_default = (argc > 1 && !arg1_is_launcher) ? argv[1] : "Editor.lua";
		// Pak boot: run Player.lua against the pak's boot scene. The script is
		// read through the asset backend below, so a packed Player.lua wins
		// over the loose one when the pak carries it.
		if (!pak_boot_key.empty())
		{
			filtered_args.clear();
			filtered_args.push_back(pak_boot_key);
		}
		const std::string script_path = pak_boot_key.empty() ? script_path_default : "Player.lua";

		// Forward extra command-line arguments to the script via the standard
		// Lua `arg` table (matches the convention of the `lua` interpreter):
		//   arg[0]    = script path
		//   arg[1..N] = filtered_args (launcher flags removed)
		// Editor.lua reads arg[1] as an optional startup-scene override.
		sol::table arg_tbl = lua.create_named_table("arg");
		arg_tbl[0] = script_path;
		for (size_t i = 0; i < filtered_args.size(); ++i)
			arg_tbl[static_cast<int>(i) + 1] = filtered_args[i];

		FURYI << "Loading Lua script: " << script_path;

		// With a pak mounted the launcher script may live inside it; read
		// through the backend (falls back to disk transparently).
		std::string script_source;
		const bool read_via_backend = fury::AssetBackend::HasMountedPak();
		bool script_found = true;
		if (read_via_backend)
			script_found = fury::FileUtil::LoadString(script_path, script_source);

		if (!script_found)
		{
			FURYE << "Lua script not found (pak or disk): " << script_path;
			exit_code = 1;
		}
		else
		{
		sol::protected_function_result result = read_via_backend
			? lua.safe_script(script_source, &sol::script_pass_on_error)
			: lua.safe_script_file(script_path, &sol::script_pass_on_error);
		if (!result.valid())
		{
			sol::error err = result;
			FURYE << "Lua error: " << err.what();
			exit_code = 1;
		}

		// If the engine reported a screenshot exit code, prefer it over
		// whatever the script's run-status produced.
		if (launcher_options.exit_code != -1)
			exit_code = launcher_options.exit_code;
		}

	}
	application.Close();

	fury::Engine::Shutdown();
#if defined(FURY_UI_TEST_HOST)
	// A UI automation run reports its own result (failed / empty / timeout).
	if (fury::UiTestHost::Ran())
		exit_code = fury::UiTestHost::ExitCode();
#endif
	return exit_code;
}
