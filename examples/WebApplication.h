#ifndef FURY_WEB_APPLICATION_H_
#define FURY_WEB_APPLICATION_H_

#include <memory>
#include <string>

#include <Fury/LuaBindings.h>
#include <Fury/Platform/PlatformWindow.h>
#include <Fury/RHI/WebGPU/RHIWebGPUDevice.h>

#include "RuntimeApplication.h"

namespace fury
{
	class WebApplication
	{
	public:
		WebApplication();

		void Start();

	private:
		enum class State
		{
			LoadingPak,
			RequestingDevice,
			Probing,
			BootingLua,
			Running,
			Closing,
			Failed
		};

		static void Frame(void* userdata);
		void Tick();
		void BootLua();
		void DismissWebSplash();
		void Fail(const std::string& phase, const std::string& message);
		void Close();

		State m_State = State::LoadingPak;
		std::unique_ptr<PlatformWindow> m_Window;
		std::unique_ptr<RHIWebGPUDevice> m_Device;
		std::unique_ptr<RuntimeApplication> m_Runtime;
		LuaBindings::LauncherEngineOptions m_Options;
		std::string m_BootEntry;
		std::uint64_t m_ProbeReadback = 0;
		bool m_EngineInitialized = false;
		bool m_LoopScheduled = false;
		bool m_SplashDismissed = false;
	};

	int RunWebApplication();
}

#endif
