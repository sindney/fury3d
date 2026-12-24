#include "WebApplication.h"

#include <emscripten.h>
#include <emscripten/html5.h>

#include <algorithm>
#include <sol/sol.hpp>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>
#include <unistd.h>

#include <Fury/AssetBackend.h>
#include <Fury/AssetLoader.h>
#include <Fury/Engine.h>
#include <Fury/FileUtil.h>
#include <Fury/Log.h>
#include <Fury/InputUtil.h>
#include <Fury/PhysicsWorld.h>
#include <Fury/RHI/RHIBackend.h>
#include <Fury/RHI/WebGPU/WebGPUResources.h>

namespace fury
{
	namespace
	{
		void ReportFatal(const std::string& phase, const std::string& message)
		{
			EM_ASM({
				Module.printErr(UTF8ToString($1));
				window.Fury.fatal(UTF8ToString($0), UTF8ToString($1));
			}, phase.c_str(), message.c_str());
		}

		RHIWindowInfo MakeWindowInfo(PlatformWindow& window)
		{
			RHIWindowInfo info;
			info.NativeWindow = window.GetNativeWindowDesc();
			info.LogicalSize = window.GetSize();
			info.DrawableSize = window.GetDrawableSize();
			info.DisplayScale = window.GetDisplayScale();
			return info;
		}

		sol::state* s_SelfTestLua = nullptr;
	}

	WebApplication::WebApplication() = default;

	void WebApplication::Start()
	{
		EM_ASM({ window.Fury.setStatus('Loading game pak'); });
		mkdir("/game", 0777);
		if (chdir("/game") != 0)
		{
			Fail("Pak", "cannot select /game as the virtual working directory");
			return;
		}
		std::ifstream pak("/game/game.pak", std::ios::binary);
		if (!pak.good())
		{
			Fail("Pak", "/game/game.pak was not preloaded into the deployment");
			return;
		}
		pak.close();
		std::string error;
		if (!AssetBackend::MountPak("/game/game.pak", error))
		{
			Fail("Pak", error.empty() ? "cannot mount /game/game.pak" : error);
			return;
		}
		m_BootEntry = AssetBackend::MountedBootEntry();
		if (m_BootEntry.empty())
		{
			Fail("Pak", "/game/game.pak has no boot entry");
			return;
		}

		m_Window = CreatePlatformWindow(WindowBackend::SDL);
		WindowCreateDesc desc;
		desc.Title = "Fury3D";
		desc.GraphicsApi = WindowGraphicsApi::None;
		desc.Size = { 1280, 720 };
		if (m_Window == nullptr || !m_Window->Create(desc))
		{
			Fail("SDL", "cannot create the browser canvas");
			return;
		}
		if (!Engine::Initialize(*m_Window, 0, LogLevel::DBUG, "/game/Log.txt"))
		{
			Fail("Engine", "engine initialization failed");
			return;
		}
		PhysicsWorld::Instance()->SetSimulationEnabled(true);
		m_EngineInitialized = true;

		m_State = State::RequestingDevice;
		EM_ASM({ window.Fury.setStatus('Requesting WebGPU device'); });
		m_Device = std::make_unique<RHIWebGPUDevice>();
		m_Device->InitializeAsync(MakeWindowInfo(*m_Window),
			[this](bool ok, const std::string& error)
			{
				if (m_State != State::RequestingDevice) return;
				if (!ok)
				{
					Fail("WebGPU", error);
					return;
				}
				RHI::AdoptDevice(m_Device.release());
				if (!RHI::ProbeActiveDevice(static_cast<int>(m_Window->GetDrawableSize().Width),
					static_cast<int>(m_Window->GetDrawableSize().Height)))
				{
					Fail("WebGPU probe", "the initial render probe failed");
					return;
				}
				m_State = State::Probing;
				RHIReadbackRequest capture;
				capture.Backbuffer = true;
				m_ProbeReadback = GRHIDevice->RequestReadback(capture);
				if (m_ProbeReadback == 0)
				{
					Fail("WebGPU probe", "cannot request asynchronous probe readback");
					return;
				}
				m_LoopScheduled = true;
				emscripten_set_main_loop_arg(&WebApplication::Frame, this, 0, 0);
			});
	}

	void WebApplication::BootLua()
	{
		EM_ASM({ window.Fury.setStatus('Booting Lua'); });
		m_Runtime = std::make_unique<RuntimeApplication>(m_Options, *m_Window);
		sol::state& lua = m_Runtime->Lua();
		s_SelfTestLua = &lua;
		const int hdr = EM_ASM_INT({
			const value = new URLSearchParams(window.location.search).get('hdr');
			return value === '0' ? 0 : (value === '1' ? 1 : 2);
		});
		if (hdr != 2) lua["FURY_HDR"] = hdr;
		const int deterministic = EM_ASM_INT({
			return new URLSearchParams(window.location.search).get('deterministic') === '1' ? 1 : 0;
		});
		if (deterministic) lua["FURY_DETERMINISTIC"] = 1;
		const bool cityShowcase = m_BootEntry.size() >= 8
			&& m_BootEntry.compare(m_BootEntry.size() - 8, 8, "city.bin") == 0
			&& FileUtil::FileExist("FeatureGame.lua");
		const std::string scriptPath = cityShowcase ? "FeatureGame.lua" : "Player.lua";
		lua["FURY_BOOT_SCENE"] = m_BootEntry;
		sol::table args = lua.create_named_table("arg");
		args[0] = scriptPath;
		args[1] = m_BootEntry;
		std::string source;
		FURYI << "Loading Lua script: " << scriptPath;
		if (!FileUtil::LoadString(scriptPath, source))
		{
			Fail("Lua", scriptPath + " is missing from the game pak");
			return;
		}
		sol::protected_function_result result = lua.safe_script(source, &sol::script_pass_on_error);
		if (!result.valid())
		{
			sol::error error = result;
			Fail("Lua", error.what());
			return;
		}
		if (!Engine::IsRunActive())
		{
			Fail("Lua", scriptPath + " returned without calling Engine.run");
			return;
		}
		if (EM_ASM_INT({ return window.Fury.failed ? 1 : 0; }) != 0)
		{
			m_State = State::Failed;
			return;
		}
		m_State = State::Running;
		EM_ASM({
			window.Fury.mark('single_threaded_services', $0);
			window.Fury.mark('texture_compression_bc', $1);
		}, PhysicsWorld::Instance()->IsSingleThreaded() && AssetLoader::Get().GetMode() == AssetLoader::Mode::Inline,
			static_cast<RHIWebGPUDevice*>(GRHIDevice)->GetContext().TextureCompressionBC);
		m_LoopScheduled = true;
		emscripten_set_main_loop_arg(&WebApplication::Frame, this, 0, 0);
		EM_ASM({
			window.Fury.setStatus("");
			window.Fury.mark('running');
			document.getElementById('canvas').focus();
		});
	}

	void WebApplication::Frame(void* userdata)
	{
		static_cast<WebApplication*>(userdata)->Tick();
	}

	void WebApplication::Tick()
	{
		if (m_State != State::Running && m_State != State::Probing) return;
		if (GRHIDevice != nullptr)
		{
			auto& context = static_cast<RHIWebGPUDevice*>(GRHIDevice)->GetContext();
			if (webgpu::HasErrors(context))
			{
				Fail("WebGPU", webgpu::ErrorText(context));
				return;
			}
		}
		if (m_State == State::Probing)
		{
			RHIReadbackResult result;
			if (!GRHIDevice->TakeReadbackResult(m_ProbeReadback, result)) return;
			emscripten_cancel_main_loop();
			m_LoopScheduled = false;
			bool valid = result.Error.empty() && result.Pixels.Pixels.size() >= 4;
			if (valid)
			{
				const size_t center = (static_cast<size_t>(result.Pixels.Height / 2) * result.Pixels.Width
					+ result.Pixels.Width / 2) * 4;
				valid = result.Pixels.Pixels[center] == 0 && result.Pixels.Pixels[center + 1] == 255
					&& result.Pixels.Pixels[center + 2] == 0 && result.Pixels.Pixels[center + 3] == 255;
			}
			if (!valid)
			{
				Fail("WebGPU probe", result.Error.empty() ? "probe pixel or diagnostics mismatch" : result.Error);
				return;
			}
			EM_ASM({ window.Fury.mark('webgpu_probe_ok'); });
			m_State = State::BootingLua;
			BootLua();
			return;
		}
		if (!Engine::StepFrame())
		{
			DismissWebSplash();
			Close();
			return;
		}
		if (m_State == State::Running)
			DismissWebSplash();
	}

	void WebApplication::DismissWebSplash()
	{
		if (m_SplashDismissed) return;
		m_SplashDismissed = true;
		EM_ASM({ window.Fury.dismissSplash(); });
	}

	void WebApplication::Close()
	{
		if (m_State == State::Closing) return;
		DismissWebSplash();
		m_State = State::Closing;
		if (m_LoopScheduled)
		{
			emscripten_cancel_main_loop();
			m_LoopScheduled = false;
		}
		Engine::EndRun();
		s_SelfTestLua = nullptr;
		if (m_Runtime) m_Runtime->Close();
		Engine::Shutdown();
		EM_ASM({ window.Fury.mark('closed'); });
	}

	void WebApplication::Fail(const std::string& phase, const std::string& message)
	{
		if (m_State == State::Failed) return;
		const bool startupFailure = m_State != State::Running;
		m_State = State::Failed;
		if (m_LoopScheduled)
		{
			emscripten_cancel_main_loop();
			m_LoopScheduled = false;
		}
		if (m_EngineInitialized) { FURYE << phase << ": " << message; }
		else std::cerr << phase << ": " << message << std::endl;
		if (GRHIDevice != nullptr)
			fury::CancelReadbacks(static_cast<RHIWebGPUDevice*>(GRHIDevice)->GetContext());
		if (startupFailure)
		{
			if (GRHIDevice != nullptr) RHI::DestroyDevice();
		}
		else
		{
			Engine::EndRun();
			s_SelfTestLua = nullptr;
			if (m_Runtime) m_Runtime->Close();
			Engine::Shutdown();
		}
		ReportFatal(phase, message);
	}

	int RunWebApplication()
	{
		static WebApplication application;
		application.Start();
		emscripten_exit_with_live_runtime();
		return 0;
	}
}

namespace
{
	std::unordered_set<int> s_PendingCaptures;
	std::unordered_map<int, fury::RHIReadbackResult> s_CompletedCaptures;
}

extern "C"
{
	int fury_web_capture_request()
	{
		if (fury::GRHIDevice == nullptr) return 0;
		fury::RHIReadbackRequest request;
		request.Backbuffer = true;
		const int id = static_cast<int>(fury::GRHIDevice->RequestReadback(request));
		if (id > 0) s_PendingCaptures.insert(id);
		return id;
	}

	int fury_web_buffer_capture_request()
	{
		if (fury::GRHIDevice == nullptr) return 0;
		const std::uint32_t expected = 0x12345678;
		fury::RHIBufferDesc desc;
		desc.Name = "Browser buffer readback self-test";
		desc.Type = fury::RHIBufferType::VERTEX;
		desc.Size = sizeof(expected);
		auto buffer = fury::GRHIDevice->CreateBuffer(desc, &expected);
		fury::RHIReadbackRequest request;
		request.Buffer.Buffer = buffer;
		request.Buffer.Size = sizeof(expected);
		const int id = static_cast<int>(fury::GRHIDevice->RequestReadback(request));
		if (id > 0) s_PendingCaptures.insert(id);
		return id;
	}

	int fury_web_capture_status(int id)
	{
		auto completed = s_CompletedCaptures.find(id);
		if (completed != s_CompletedCaptures.end()) return completed->second.Error.empty() ? 1 : 2;
		if (s_PendingCaptures.find(id) == s_PendingCaptures.end() || fury::GRHIDevice == nullptr) return -1;
		fury::RHIReadbackResult result;
		if (!fury::GRHIDevice->TakeReadbackResult(static_cast<std::uint64_t>(id), result)) return 0;
		s_PendingCaptures.erase(id);
		const int status = result.Error.empty() ? 1 : 2;
		if (!result.Error.empty()) FURYE << "Browser capture " << id << ": " << result.Error;
		s_CompletedCaptures.emplace(id, std::move(result));
		return status;
	}

	int fury_web_capture_size(int id)
	{
		auto it = s_CompletedCaptures.find(id);
		if (it == s_CompletedCaptures.end()) return 0;
		const size_t size = !it->second.Pixels.Pixels.empty() ? it->second.Pixels.Pixels.size() : it->second.Buffer.Bytes.size();
		return static_cast<int>(std::min<size_t>(size, 0x7fffffff));
	}

	int fury_web_capture_read(int id, unsigned char* destination, int capacity)
	{
		auto it = s_CompletedCaptures.find(id);
		if (it == s_CompletedCaptures.end() || destination == nullptr || capacity <= 0) return 0;
		const auto& bytes = !it->second.Pixels.Pixels.empty() ? it->second.Pixels.Pixels : it->second.Buffer.Bytes;
		const int count = static_cast<int>(std::min<size_t>(bytes.size(), static_cast<size_t>(capacity)));
		std::memcpy(destination, bytes.data(), static_cast<size_t>(count));
		s_CompletedCaptures.erase(it);
		return count;
	}

	int fury_web_physics_selftest()
	{
		if (fury::s_SelfTestLua == nullptr) return 0;
		std::string source;
		if (!fury::FileUtil::LoadString("WebSelfTest.lua", source)) return 0;
		sol::protected_function_result result = fury::s_SelfTestLua->safe_script(source, &sol::script_pass_on_error);
		if (!result.valid()) return 0;
		const double y = result.get<double>();
		return y >= 48.0 && y <= 54.0 ? 1 : 0;
	}

	int fury_web_loader_selftest()
	{
		auto& loader = fury::AssetLoader::Get();
		if (loader.GetMode() != fury::AssetLoader::Mode::Inline) return 0;
		auto request = [](std::uint64_t offset, std::uint64_t key, std::uint64_t generation) {
			fury::AssetLoader::ReadRequest request;
			request.path = "Projects/city/Terrain/grass.png";
			request.packed = true;
			request.offset = offset;
			request.size = offset == 0 ? fury::AssetLoader::WholeAsset : 16;
			request.key = key;
			request.generation = generation;
			return request;
		};
		constexpr std::uint64_t base = 900000;
		if (!loader.SubmitRead(request(0, base, base))) return 0;
		loader.Pump(1, 1);
		if (!loader.SubmitRead(request(80, base + 1, base + 1))) return 0;
		loader.Pump(1, 1);
		if (!loader.SubmitRead(request(96, base + 2, base + 2))) return 0;
		loader.CancelGeneration(base + 2);
		for (int i = 0; i < 3; ++i)
			if (!loader.SubmitRead(request(112 + i * 16, base + 3 + i, base + 3 + i))) return 0;
		loader.Pump(1, 1);
		const size_t remaining = loader.GetStats().queuedRequests;
		loader.Flush();
		std::vector<fury::AssetLoader::ReadResult> results;
		loader.TakeResults(results, 16, std::numeric_limits<std::uint64_t>::max());
		size_t found = 0;
		bool valid = remaining >= 2;
		for (auto& result : results)
		{
			if (result.request.key < base || result.request.key > base + 5) continue;
			++found;
			if (result.request.key == base + 2)
			{
				valid = valid && result.cancelled;
				continue;
			}
			valid = valid && result.Succeeded();
			if (result.request.key == base)
			{
				const unsigned char magic[] = { 0xAB, 0x4B, 0x54, 0x58 };
				valid = valid && result.bytes.size() > 96 && std::memcmp(result.bytes.data(), magic, sizeof(magic)) == 0;
			}
			else
			{
				valid = valid && result.bytes.size() == 16;
			}
		}
		if (found != 6 || !valid) return 0;
		for (const auto& result : results)
			if (result.request.key == base + 1)
			{
				const auto whole = std::find_if(results.begin(), results.end(), [](const auto& candidate) {
					return candidate.request.key == base;
				});
				if (whole == results.end() || std::memcmp(whole->bytes.data() + 80, result.bytes.data(), 16) != 0)
					return 0;
			}
		FURYI << "Browser inline loader self-test passed";
		return 1;
	}

	double fury_web_time()
	{
		return static_cast<double>(fury::Engine::GetTime());
	}

	int fury_web_ui_setup()
	{
		if (fury::s_SelfTestLua == nullptr) return 0;
		std::string source;
		if (!fury::FileUtil::LoadString("WebInput.lua", source)) return 0;
		return fury::s_SelfTestLua->safe_script(source, &sol::script_pass_on_error).valid() ? 1 : 0;
	}

	int fury_web_ui_selftest()
	{
		return fury::s_SelfTestLua != nullptr && (*fury::s_SelfTestLua)["_web_clicked"].get_or(false) ? 1 : 0;
	}

	void fury_web_grab_mouse()
	{
		fury::InputUtil::Instance()->SetCursorGrabbed(true);
	}

	void fury_web_force_device_loss()
	{
		if (fury::GRHIDevice == nullptr) return;
		auto& context = static_cast<fury::RHIWebGPUDevice*>(fury::GRHIDevice)->GetContext();
		if (context.Device != nullptr) wgpuDeviceDestroy(context.Device);
	}

	int fury_web_input_state()
	{
		auto& input = fury::InputUtil::Instance();
		int state = input->GetWindowFocused() ? 1 : 0;
		for (int i = 0; i < fury::KeyCount; ++i)
			if (input->GetKeyDown(static_cast<fury::Key>(i))) { state |= 2; break; }
		for (int i = 0; i < fury::MouseButtonCount; ++i)
			if (input->GetMouseDown(static_cast<fury::MouseButton>(i))) { state |= 4; break; }
		if (input->GetMouseWheel() != 0.0f) state |= 8;
		if (input->GetCursorGrabbed()) state |= 16;
		return state;
	}
}
