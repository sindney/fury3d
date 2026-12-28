#include "Fury/RenderThread.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <future>
#include <iostream>

#include "Fury/GLLoader.h"
#include "Fury/ConfigLayers.h"
#include "Fury/ConsoleManager.h"
#include "Fury/Log.h"
#include "Fury/ProfilerGpu.h"
#include "Fury/RHI/RHIDevice.h"

namespace fury
{
	RenderThread& RenderThread::Get()
	{
		static RenderThread s_Instance;
		return s_Instance;
	}

	RenderThread::~RenderThread()
	{
		Stop();
	}

	void RenderThread::SetCommandLineOverride(int value)
	{
		if (value == -1) return;
		ConfigLayers::Instance().Remember("r.renderThread", value == 0 ? "0" : "1", ConsoleSetBy::CommandLine);
	}

	bool RenderThread::ResolveEnabled(int luaOption)
	{
		ConfigLayers &layers = ConfigLayers::Instance();
#if PLATFORM_EMSCRIPTEN
		auto entry = ConsoleManager::Instance().Find("r.renderThread");
		std::string requested;
		std::string error;
		if (luaOption == 1 || (entry->GetValue(requested, error) && requested == "1"))
			FURYW << "Render threading is unavailable in the browser; forcing r.renderthread=0";
		layers.Remember("r.renderThread", "0", ConsoleSetBy::CommandLine);
		return false;
#else
		if (luaOption != -1)
			layers.Remember("r.renderThread", luaOption == 0 ? "0" : "1", ConsoleSetBy::LuaStartup);
		if (const char *env = std::getenv("FURY_RENDER_THREAD"))
		{
			if (env[0] == '0' || env[0] == '1')
				layers.Remember("r.renderThread", env[0] == '0' ? "0" : "1", ConsoleSetBy::Environment);
		}
		auto entry = ConsoleManager::Instance().Find("r.renderThread");
		std::string value;
		std::string error;
		return entry->GetValue(value, error) && value == "1";
#endif
	}

	bool RenderThread::IsRunning() const
	{
		return m_Running.load(std::memory_order_acquire);
	}

	bool RenderThread::OnRenderThread() const
	{
		return IsRunning() && std::this_thread::get_id() == m_ThreadId;
	}

	bool RenderThread::MayUseGL() const
	{
		return !IsRunning() || OnRenderThread();
	}

	void RenderThread::Start(PlatformGLContext* context, FrameExecutor executor)
	{
		ASSERT_MSG(!IsRunning(), "RenderThread::Start called twice");
		ASSERT_MSG(!m_Thread.joinable(), "RenderThread::Start without Stop");

		m_Executor = std::move(executor);

		if (context != nullptr)
			(void)context->MakeCurrent(false);

		m_GLContext = context;
		m_Quit = false;
		m_StartDone = false;
		m_StartOk = false;
		m_Thread = std::thread([this]() { ThreadMain(m_GLContext); });

		static bool s_AtExitRegistered = false;
		if (!s_AtExitRegistered)
		{
			s_AtExitRegistered = true;
			std::atexit([]() { RenderThread::Get().Stop(); });
		}

		std::unique_lock<std::mutex> lock(m_Mutex);
		m_Cv.wait(lock, [this]() { return m_StartDone; });
		if (!m_StartOk)
		{
			lock.unlock();
			m_Thread.join();
			m_GLContext = nullptr;
			if (context != nullptr)
				(void)context->MakeCurrent(true);
			ASSERT_MSG(false, "RenderThread failed to acquire the GL context");
		}
	}

	void RenderThread::Stop()
	{
		if (m_Thread.joinable())
		{
			{
				std::lock_guard<std::mutex> lock(m_Mutex);
				m_Quit = true;
			}
			m_Cv.notify_one();
			m_Thread.join();
		}

		// Run deferred resource releases before the device is destroyed.
		for (;;)
		{
			std::vector<std::function<void()>> jobs;
			{
				std::lock_guard<std::mutex> lock(m_Mutex);
				jobs.swap(m_Jobs);
			}
			if (jobs.empty()) break;
			for (auto &job : jobs) job();
		}

		m_Running.store(false, std::memory_order_release);
		if (m_GLContext != nullptr)
		{
			(void)m_GLContext->MakeCurrent(true);
			m_GLContext = nullptr;
		}
		m_Executor = nullptr;
		m_InFlight = nullptr;
		// Drop per-frame payload clones (GUI draw data) before ImGui
		// context teardown.
		m_PacketPool[0].Reset();
		m_PacketPool[1].Reset();
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Results.clear();
			m_ResultHead = 0;
			m_FreeCount = 2;
			m_FreePackets[0] = &m_PacketPool[0];
			m_FreePackets[1] = &m_PacketPool[1];
			m_StagedPacket = nullptr;
		}
	}

	void RenderThread::EnqueueJob(std::function<void()> job)
	{
		// Direct-execute on the GL-owning thread (or when not running);
		// only foreign threads queue.
		if (!IsRunning() || OnRenderThread())
		{
			job();
			return;
		}
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Jobs.emplace_back(std::move(job));
		}
		m_Cv.notify_one();
	}

	void RenderThread::Flush()
	{
		if (!IsRunning())
			return;

		std::promise<void> drained;
		std::future<void> wait = drained.get_future();
		EnqueueJob([&drained]() { drained.set_value(); });
		wait.wait();

		std::unique_lock<std::mutex> lock(m_Mutex);
		m_DoneCv.wait(lock, [this]() { return m_InFlight == nullptr || m_Quit; });
	}

	void RenderThread::ThreadMain(PlatformGLContext* context)
	{
		m_ThreadId = std::this_thread::get_id();
		FURY_SET_THREAD_NAME("render");

		const bool acquired = context == nullptr || context->MakeCurrent(true);
		m_Running.store(acquired, std::memory_order_release);
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_StartOk = acquired;
			m_StartDone = true;
		}
		m_Cv.notify_one();
		if (!acquired)
			return;

		FURY_GPU_CONTEXT();

		for (;;)
		{
			std::vector<std::function<void()>> jobs;
			FramePacket *packet = nullptr;
			{
				std::unique_lock<std::mutex> lock(m_Mutex);
				m_Cv.wait(lock, [this]() { return m_Quit || !m_Jobs.empty() || m_InFlight != nullptr; });
				if (m_Quit)
					break;
				jobs.swap(m_Jobs);
				packet = m_InFlight;
			}
			for (auto &job : jobs)
				job();
			if (packet != nullptr)
			{
				m_Executor(*packet);
				{
					std::lock_guard<std::mutex> lock(m_Mutex);
					m_InFlight = nullptr;
					FrameResult result(packet);
					for (size_t i = 0; i < packet->lights.size(); ++i)
					{
						const auto &sr = packet->shadowResults[i];
						if (sr.texture)
							result.shadowTextures[packet->lights[i].nodeKey] = sr.texture;
						if (sr.hasShadowTile)
							result.shadowTiles[packet->lights[i].nodeKey] = {
								sr.shadowRect, sr.shadowExpandedRect, sr.shadowTier, sr.shadowTileAge };
					}
					m_Results.push_back(std::move(result));
				}
				m_DoneCv.notify_all();
			}
		}

		m_Running.store(false, std::memory_order_release);
		if (context != nullptr)
			(void)context->MakeCurrent(false);
	}

	void RenderThread::ExecuteInline(FramePacket &packet)
	{
		ASSERT_MSG(!IsRunning(), "ExecuteInline while the render thread is running");
		ASSERT_MSG(m_Executor != nullptr, "ExecuteInline without an executor");
		m_Executor(packet);
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			FrameResult result(&packet);
			for (size_t i = 0; i < packet.lights.size(); ++i)
			{
				const auto &sr = packet.shadowResults[i];
				if (sr.texture)
					result.shadowTextures[packet.lights[i].nodeKey] = sr.texture;
				if (sr.hasShadowTile)
					result.shadowTiles[packet.lights[i].nodeKey] = {
						sr.shadowRect, sr.shadowExpandedRect, sr.shadowTier, sr.shadowTileAge };
			}
			m_Results.push_back(std::move(result));
		}
	}

	void RenderThread::SetExecutor(FrameExecutor executor)
	{
		ASSERT_MSG(!IsRunning(), "SetExecutor while the render thread is running");
		m_Executor = std::move(executor);
	}

	FramePacket *RenderThread::AcquirePacket()
	{
		for (;;)
		{
			{
				std::lock_guard<std::mutex> lock(m_Mutex);
				if (m_FreeCount > 0)
					return m_FreePackets[--m_FreeCount];
			}
			FrameResult fr;
			if (!PollFrameResult(fr))
				WaitFrameResult(fr);
		}
	}

	void RenderThread::StagePacket(FramePacket *packet)
	{
		// Game-thread only. A second Execute in one loop iteration drops
		// the earlier packet back into the pool.
		if (m_StagedPacket != nullptr && m_StagedPacket != packet)
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_FreePackets[m_FreeCount++] = m_StagedPacket;
		}
		m_StagedPacket = packet;
	}

	FramePacket *RenderThread::PeekStagedPacket()
	{
		return m_StagedPacket;
	}

	FramePacket *RenderThread::TakeStagedPacket()
	{
		FramePacket *packet = m_StagedPacket;
		m_StagedPacket = nullptr;
		return packet;
	}

	void RenderThread::SubmitFrame(FramePacket *packet)
	{
		if (!IsRunning())
		{
			ExecuteInline(*packet);
			return;
		}
		std::unique_lock<std::mutex> lock(m_Mutex);
		m_DoneCv.wait(lock, [this]() { return m_InFlight == nullptr || m_Quit; });
		if (m_Quit)
		{
			m_FreePackets[m_FreeCount++] = packet;
			return;
		}
		m_InFlight = packet;
		lock.unlock();
		m_Cv.notify_one();
	}

	bool RenderThread::PollFrameResult(FrameResult &out)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (m_ResultHead >= m_Results.size())
			return false;
		out = m_Results[m_ResultHead++];
		if (m_ResultHead >= m_Results.size())
		{
			m_Results.clear();
			m_ResultHead = 0;
		}
		m_FreePackets[m_FreeCount++] = out.packet;
		return true;
	}

	void RenderThread::WaitFrameResult(FrameResult &out)
	{
		std::unique_lock<std::mutex> lock(m_Mutex);
		m_DoneCv.wait(lock, [this]()
		{
			return m_ResultHead < m_Results.size() || m_Quit;
		});
		if (m_ResultHead < m_Results.size())
		{
			out = m_Results[m_ResultHead++];
			if (m_ResultHead >= m_Results.size())
			{
				m_Results.clear();
				m_ResultHead = 0;
			}
			m_FreePackets[m_FreeCount++] = out.packet;
		}
	}

	void RenderThread::BeginLoopFrame()
	{
		++m_LoopFrameIndex;
	}

	std::uint64_t RenderThread::CurrentFrameIndex() const
	{
		return m_LoopFrameIndex;
	}

	bool RenderThread::CaptureBackBuffer(ReadbackRequest &out)
	{
		if (!IsRunning())
			return false;
		out.pixels = std::make_shared<std::vector<unsigned char>>();
		std::promise<bool> done;
		std::future<bool> wait = done.get_future();
		auto pixels = out.pixels;
		unsigned int *w = &out.w;
		unsigned int *h = &out.h;
		EnqueueJob([this, pixels, w, h, &done]()
		{
			if (GRHIDevice == nullptr)
			{
				done.set_value(false);
				return;
			}
			RHIPixelData data;
			if (!GRHIDevice->ReadbackBackbuffer(data))
			{
				done.set_value(false);
				return;
			}
			*w = static_cast<unsigned int>(data.Width);
			*h = static_cast<unsigned int>(data.Height);
			pixels->swap(data.Pixels);
			done.set_value(true);
		});
		return wait.get();
	}

	int RenderThread::RunSmokeTest(PlatformWindow& window, int frames)
	{
		if (frames <= 0)
			frames = 120;
		PlatformGLContext* context = window.GetGLContext();
		if (context == nullptr)
		{
			std::cerr << "render-thread-smoke: an OpenGL context is required\n";
			return 1;
		}

		(void)context->MakeCurrent(false);

		std::atomic<int> presented{ 0 };
		std::atomic<int> mismatches{ 0 };

		const WindowSize size = window.GetDrawableSize();

		std::thread worker([&]()
		{
			FURY_SET_THREAD_NAME("render");
			if (!context->MakeCurrent(true))
			{
				std::cerr << "render-thread-smoke: MakeCurrent(true) failed on render thread\n";
				mismatches = -1;
				return;
			}
			FURY_GPU_CONTEXT();

			for (int i = 0; i < frames; ++i)
			{
				const float t = static_cast<float>(i) / static_cast<float>(frames);
				const unsigned char r = static_cast<unsigned char>(t * 255.0f);
				const unsigned char b = static_cast<unsigned char>((1.0f - t) * 255.0f);
				glClearColor(t, 0.2f, 1.0f - t, 1.0f);
				glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

				unsigned char px[4] = { 0, 0, 0, 0 };
				glReadPixels(static_cast<GLint>(size.Width / 2), static_cast<GLint>(size.Height / 2),
					1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
				if (std::abs((int)px[0] - (int)r) > 4 || std::abs((int)px[2] - (int)b) > 4
					|| px[1] != 51)
					++mismatches;

				context->Present();
				FURY_GPU_COLLECT();
				FURY_FRAME;
				++presented;
			}

			(void)context->MakeCurrent(false);
		});

		while (presented.load() < frames && mismatches.load() >= 0 && window.IsOpen())
		{
			PlatformEvent event;
			while (window.PollEvent(event))
			{
				if (event.Type == PlatformEventType::Closed)
					window.Close();
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}

		worker.join();
		(void)context->MakeCurrent(true);

		if (mismatches.load() != 0)
		{
			std::cerr << "render-thread-smoke: FAILED (" << mismatches.load()
				<< " pixel mismatches or handoff error)\n";
			return 1;
		}
		std::cout << "render-thread-smoke: OK, " << presented.load()
			<< " frames presented from the render thread\n";
		return 0;
	}
}
