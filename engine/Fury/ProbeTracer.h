#ifndef _FURY_PROBE_TRACER_H_
#define _FURY_PROBE_TRACER_H_

#include <atomic>

#include "Fury/ProbeSnapshot.h"
#include "Fury/ProbeVolumeAsset.h"

namespace fury
{
	FURY_API bool TraceProbeVolume(const ProbeSnapshot &snapshot, const ProbePlacementResult &placement,
		const ProbeVolumeBakeSettings &settings, unsigned int jobs, ProbeVolumeData &result,
		std::atomic<std::uint32_t> *completedProbes, std::atomic<bool> *cancelled, std::string &error);

	FURY_API void DilateProbeVolume(ProbeVolumeData &data);
	FURY_API void InitializeProbeSeams(ProbeVolumeData &data);
}

#endif // _FURY_PROBE_TRACER_H_
