#ifndef _FURY_PROBE_BAKE_JOB_H_
#define _FURY_PROBE_BAKE_JOB_H_

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "Fury/AdaptiveProbeVolume.h"
#include "Fury/ProbeSnapshot.h"

namespace fury
{
	class Scene;

	FURY_API std::uint64_t ComputeProbePlacementHash(const AdaptiveProbeVolume &volume, const BoxBounds &worldBounds);
	FURY_API std::uint64_t ComputeProbeQualityHash(const ProbeVolumeBakeSettings &settings);

	enum class ProbeBakeState : std::uint32_t
	{
		Idle = 0,
		Ready,
		Running,
		Completed,
		Failed,
		Cancelled,
		Integrated
	};

	struct ProbeBakeOptions
	{
		int Samples = -1;
		int Bounces = -1;
		unsigned int Jobs = 1;
		std::string OutputPath;
	};

	struct ProbeBakeStatistics
	{
		std::uint32_t BrickCount = 0;
		std::uint32_t ProbeCount = 0;
		std::uint32_t InvalidProbeCount = 0;
		std::uint64_t AtlasBytes = 0;
		std::uint64_t IndirectionBytes = 0;
		double ElapsedSeconds = 0.0;
		std::string ContentHash;
		std::string OutputPath;
	};

	class FURY_API ProbeBakeJob : public std::enable_shared_from_this<ProbeBakeJob>
	{
	public:
		using Ptr = std::shared_ptr<ProbeBakeJob>;
		static Ptr Create();

		~ProbeBakeJob();

		bool Prepare(const std::shared_ptr<Scene> &scene, const std::shared_ptr<AdaptiveProbeVolume> &volume,
			const ProbeBakeOptions &options = {});
		bool Start();
		bool Run();
		void Wait();
		void Cancel() { m_Cancelled.store(true, std::memory_order_relaxed); }
		bool Integrate();

		ProbeBakeState GetState() const { return m_State.load(std::memory_order_relaxed); }
		const std::string &GetError() const { return m_Error; }
		float GetProgress() const;
		double GetElapsedSeconds() const;
		const ProbeBakeStatistics &GetStatistics() const { return m_Statistics; }
		const ProbeVolumeData &GetResultData() const { return m_Data; }
		const ProbePlacementResult &GetPlacement() const { return m_Placement; }
		const ProbeSnapshot &GetSnapshot() const { return *m_Snapshot; }

	private:
		bool Fail(ProbeBakeState state, const std::string &error);

		std::shared_ptr<Scene> m_Scene;
		std::shared_ptr<AdaptiveProbeVolume> m_Volume;
		std::shared_ptr<ProbeSnapshot> m_Snapshot;
		ProbePlacementResult m_Placement;
		ProbeVolumeBakeSettings m_Settings;
		ProbeVolumeData m_Data;
		ProbeBakeStatistics m_Statistics;
		std::string m_OutputPath;
		std::string m_Error;
		unsigned int m_Jobs = 1;
		std::atomic<ProbeBakeState> m_State{ ProbeBakeState::Idle };
		std::atomic<std::uint32_t> m_CompletedProbes{ 0 };
		std::atomic<bool> m_Cancelled{ false };
		std::thread m_Thread;
		std::chrono::steady_clock::time_point m_StartTime;
		double m_ElapsedSeconds = 0.0;
	};
}

#endif // _FURY_PROBE_BAKE_JOB_H_
