#ifndef _FURY_RENDER_METRICS_H_
#define _FURY_RENDER_METRICS_H_

#include <atomic>
#include <cstdint>

#include "Macros.h"
#include "RHI/RHITypes.h"

namespace fury
{
	namespace RenderMetrics
	{
		struct Snapshot
		{
			double gameFrameSeconds = 0.0;
			double renderCpuMilliseconds = 0.0;
			std::uint64_t drawCalls = 0;
			std::uint64_t primitives = 0;
			std::uint64_t passes = 0;
			bool primitivesComplete = true;
		};

		FURY_API void SetGameFrameTime(double seconds);
		FURY_API void BeginFrame();
		FURY_API void RecordDraw(unsigned int count, unsigned int instances, RHIPrimitiveMode mode);
		FURY_API void RecordIndirectDraw();
		FURY_API void RecordPass();
		FURY_API void EndFrame(double renderCpuMilliseconds);
		FURY_API Snapshot GetSnapshot();
	}
}

#endif // _FURY_RENDER_METRICS_H_
