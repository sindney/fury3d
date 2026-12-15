#include "RenderMetrics.h"

namespace fury
{
	namespace RenderMetrics
	{
		namespace
		{
			std::atomic<double> s_GameFrameSeconds{0.0};
			std::atomic<double> s_RenderCpuMilliseconds{0.0};
			std::atomic<std::uint64_t> s_DrawCalls{0};
			std::atomic<std::uint64_t> s_Primitives{0};
			std::atomic<std::uint64_t> s_Passes{0};
			std::atomic<std::uint64_t> s_LastDrawCalls{0};
			std::atomic<std::uint64_t> s_LastPrimitives{0};
			std::atomic<std::uint64_t> s_LastPasses{0};
			std::atomic<bool> s_PrimitivesComplete{true};
			std::atomic<bool> s_LastPrimitivesComplete{true};
			std::atomic<std::uint64_t> s_SnapshotVersion{0};

			std::uint64_t PrimitiveCount(unsigned int count, unsigned int instances, RHIPrimitiveMode mode)
			{
				std::uint64_t primitives = 0;
				switch (mode)
				{
				case RHIPrimitiveMode::TRIANGLES: primitives = count / 3; break;
				case RHIPrimitiveMode::LINES: primitives = count / 2; break;
				case RHIPrimitiveMode::LINE_STRIP: primitives = count > 0 ? count - 1 : 0; break;
				case RHIPrimitiveMode::LINE_LOOP: primitives = count >= 2 ? count : 0; break;
				}
				return primitives * instances;
			}
		}

		void SetGameFrameTime(double seconds)
		{
			s_GameFrameSeconds.store(seconds, std::memory_order_relaxed);
		}

		void BeginFrame()
		{
			s_DrawCalls.store(0, std::memory_order_relaxed);
			s_Primitives.store(0, std::memory_order_relaxed);
			s_Passes.store(0, std::memory_order_relaxed);
			s_PrimitivesComplete.store(true, std::memory_order_relaxed);
		}

		void RecordDraw(unsigned int count, unsigned int instances, RHIPrimitiveMode mode)
		{
			s_DrawCalls.fetch_add(1, std::memory_order_relaxed);
			s_Primitives.fetch_add(PrimitiveCount(count, instances, mode), std::memory_order_relaxed);
		}

		void RecordIndirectDraw()
		{
			s_DrawCalls.fetch_add(1, std::memory_order_relaxed);
			s_PrimitivesComplete.store(false, std::memory_order_relaxed);
		}

		void RecordPass()
		{
			s_Passes.fetch_add(1, std::memory_order_relaxed);
		}

		void EndFrame(double renderCpuMilliseconds)
		{
			s_SnapshotVersion.fetch_add(1, std::memory_order_acq_rel);
			s_LastDrawCalls.store(s_DrawCalls.load(std::memory_order_relaxed), std::memory_order_relaxed);
			s_LastPrimitives.store(s_Primitives.load(std::memory_order_relaxed), std::memory_order_relaxed);
			s_LastPasses.store(s_Passes.load(std::memory_order_relaxed), std::memory_order_relaxed);
			s_LastPrimitivesComplete.store(s_PrimitivesComplete.load(std::memory_order_relaxed), std::memory_order_relaxed);
			s_RenderCpuMilliseconds.store(renderCpuMilliseconds, std::memory_order_relaxed);
			s_SnapshotVersion.fetch_add(1, std::memory_order_acq_rel);
		}

		Snapshot GetSnapshot()
		{
			Snapshot snapshot;
			std::uint64_t version = 0;
			do
			{
				version = s_SnapshotVersion.load(std::memory_order_acquire);
				while ((version & 1) != 0) version = s_SnapshotVersion.load(std::memory_order_acquire);
				snapshot.gameFrameSeconds = s_GameFrameSeconds.load(std::memory_order_relaxed);
				snapshot.renderCpuMilliseconds = s_RenderCpuMilliseconds.load(std::memory_order_relaxed);
				snapshot.drawCalls = s_LastDrawCalls.load(std::memory_order_relaxed);
				snapshot.primitives = s_LastPrimitives.load(std::memory_order_relaxed);
				snapshot.passes = s_LastPasses.load(std::memory_order_relaxed);
				snapshot.primitivesComplete = s_LastPrimitivesComplete.load(std::memory_order_relaxed);
			} while (version != s_SnapshotVersion.load(std::memory_order_acquire));
			return snapshot;
		}
	}
}
