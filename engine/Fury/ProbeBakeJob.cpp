#include "Fury/ProbeBakeJob.h"

#include <cmath>
#include <filesystem>

#if !PLATFORM_EMSCRIPTEN
#include "Fury/ProbeTracer.h"
#endif
#include "Fury/EntityManager.h"
#include "Fury/Scene.h"

namespace fury
{
	namespace
	{
		constexpr std::uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
		constexpr std::uint64_t kFnvPrime = 0x100000001b3ULL;

		template<typename T>
		void Absorb(std::uint64_t &hash, const T &value)
		{
			const auto *bytes = reinterpret_cast<const unsigned char *>(&value);
			for (std::size_t i = 0; i < sizeof(T); ++i)
			{
				hash ^= bytes[i];
				hash *= kFnvPrime;
			}
		}

		std::uint64_t PlacementHash(const AdaptiveProbeVolume &volume, const BoxBounds &world)
		{
			std::uint64_t hash = kFnvOffset;
			for (const Vector4 &bounds : { world.GetMin(), world.GetMax() })
			{
				Absorb(hash, bounds.x);
				Absorb(hash, bounds.y);
				Absorb(hash, bounds.z);
			}
			Absorb(hash, volume.GetMinSpacing());
			Absorb(hash, volume.GetMaxSpacing());
			Absorb(hash, ProbePlacementVersion);
			return hash;
		}

		std::uint64_t QualityHash(const ProbeVolumeBakeSettings &settings)
		{
			std::uint64_t hash = kFnvOffset;
			Absorb(hash, settings.Samples);
			Absorb(hash, settings.Bounces);
			Absorb(hash, settings.DilationIterations);
			Absorb(hash, settings.NormalBias);
			Absorb(hash, settings.SkyOcclusion);
			Absorb(hash, ProbeVolumeBakerVersion);
			Absorb(hash, ProbeVolumeSHLayoutVersion);
			return hash;
		}
	}

	std::uint64_t ComputeProbePlacementHash(const AdaptiveProbeVolume &volume, const BoxBounds &worldBounds)
	{
		return PlacementHash(volume, worldBounds);
	}

	std::uint64_t ComputeProbeQualityHash(const ProbeVolumeBakeSettings &settings)
	{
		return QualityHash(settings);
	}

#if !PLATFORM_EMSCRIPTEN
	ProbeBakeJob::Ptr ProbeBakeJob::Create()
	{
		return std::make_shared<ProbeBakeJob>();
	}

	ProbeBakeJob::~ProbeBakeJob()
	{
		Cancel();
		Wait();
	}

	bool ProbeBakeJob::Prepare(const std::shared_ptr<Scene> &scene,
		const std::shared_ptr<AdaptiveProbeVolume> &volume, const ProbeBakeOptions &options)
	{
		Wait();
		m_Scene = scene;
		m_Volume = volume;
		m_Snapshot.reset();
		m_Placement = ProbePlacementResult{};
		m_Data = ProbeVolumeData{};
		m_Statistics = ProbeBakeStatistics{};
		m_Error.clear();
		m_CompletedProbes.store(0, std::memory_order_relaxed);
		m_Cancelled.store(false, std::memory_order_relaxed);
		m_ElapsedSeconds = 0.0;
		m_Jobs = std::max(1u, options.Jobs);
		if (scene == nullptr || volume == nullptr)
			return Fail(ProbeBakeState::Failed, "probe bake requires a scene and volume");
		if (!volume->GetEnabled())
			return Fail(ProbeBakeState::Failed, "cannot bake a disabled probe volume");
		if (options.Samples == 0 || options.Samples < -1 || options.Bounces < -1 || options.Bounces > 16)
			return Fail(ProbeBakeState::Failed, "invalid sample or bounce override");
		m_Settings.Samples = options.Samples >= 0 ? static_cast<std::uint32_t>(options.Samples) : volume->GetSamples();
		m_Settings.Bounces = options.Bounces >= 0 ? static_cast<std::uint32_t>(options.Bounces) : volume->GetBounces();
		m_Settings.DilationIterations = volume->GetDilationIterations();
		m_Settings.NormalBias = volume->GetNormalBias();
		m_Settings.SkyOcclusion = volume->GetSkyOcclusion();
		if (m_Settings.Samples == 0 || m_Settings.Bounces > 16)
			return Fail(ProbeBakeState::Failed, "probe bake quality settings are invalid");
		m_OutputPath = options.OutputPath.empty() ? volume->GetAssetPath() : options.OutputPath;
		if (m_OutputPath.empty())
			return Fail(ProbeBakeState::Failed, "probe bake requires an asset output path");

		const BoxBounds worldBounds = volume->GetWorldBounds();
		ProbeSnapshotSettings snapshotSettings;
		snapshotSettings.PlacementHash = PlacementHash(*volume, worldBounds);
		snapshotSettings.QualityHash = QualityHash(m_Settings);
		m_Snapshot = std::make_shared<ProbeSnapshot>(GatherProbeSnapshot(*scene, snapshotSettings));
		if (!(*m_Snapshot))
			return Fail(ProbeBakeState::Failed, m_Snapshot->Error);

		ProbePlacementSettings placementSettings;
		placementSettings.BoundsMin = worldBounds.GetMin();
		placementSettings.BoundsMax = worldBounds.GetMax();
		placementSettings.MinSpacing = volume->GetMinSpacing();
		placementSettings.MaxSpacing = volume->GetMaxSpacing();
		m_Placement = BuildProbePlacement(placementSettings, m_Snapshot->Triangles);
		if (!m_Placement)
			return Fail(ProbeBakeState::Failed, m_Placement.Error);
		m_Statistics.BrickCount = static_cast<std::uint32_t>(m_Placement.Bricks.size());
		m_Statistics.ProbeCount = static_cast<std::uint32_t>(m_Placement.UniqueProbes.size());
		m_Statistics.AtlasBytes = m_Placement.AtlasBytes;
		m_Statistics.IndirectionBytes = static_cast<std::uint64_t>(m_Placement.Indirection.size()) * 16;
		m_Statistics.OutputPath = m_OutputPath;
		m_State.store(ProbeBakeState::Ready, std::memory_order_relaxed);
		return true;
	}

	bool ProbeBakeJob::Start()
	{
		if (m_State.load(std::memory_order_relaxed) != ProbeBakeState::Ready || m_Thread.joinable())
			return false;
		auto self = shared_from_this();
		m_Thread = std::thread([self]() { self->Run(); });
		return true;
	}

	bool ProbeBakeJob::Run()
	{
		ProbeBakeState expected = ProbeBakeState::Ready;
		if (!m_State.compare_exchange_strong(expected, ProbeBakeState::Running, std::memory_order_relaxed))
			return false;
		m_StartTime = std::chrono::steady_clock::now();
		std::string error;
		const bool ok = TraceProbeVolume(*m_Snapshot, m_Placement, m_Settings, m_Jobs, m_Data,
			&m_CompletedProbes, &m_Cancelled, error);
		m_ElapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_StartTime).count();
		if (m_Cancelled.load(std::memory_order_relaxed))
			return Fail(ProbeBakeState::Cancelled, error.empty() ? "probe bake cancelled" : error);
		if (!ok)
			return Fail(ProbeBakeState::Failed, error);
		m_Statistics.InvalidProbeCount = m_Data.InvalidProbeCount;
		m_Statistics.ElapsedSeconds = m_ElapsedSeconds;
		m_Statistics.ContentHash = m_Data.ContentHash;
		m_State.store(ProbeBakeState::Completed, std::memory_order_relaxed);
		return true;
	}

	void ProbeBakeJob::Wait()
	{
		if (m_Thread.joinable())
			m_Thread.join();
	}

	bool ProbeBakeJob::Integrate()
	{
		if (m_State.load(std::memory_order_relaxed) == ProbeBakeState::Running)
			Wait();
		if (m_State.load(std::memory_order_relaxed) != ProbeBakeState::Completed)
			return Fail(m_State.load(std::memory_order_relaxed), m_Error.empty() ? "probe bake is not complete" : m_Error);
		std::filesystem::path resolved(m_OutputPath);
		if (resolved.is_relative() && m_Scene != nullptr)
			resolved = std::filesystem::path(m_Scene->GetWorkingDir()) / resolved;
		std::string error;
		if (!WriteProbeVolumeAtomic(resolved.string(), m_Data, error, [this]() {
			return m_Cancelled.load(std::memory_order_relaxed);
		}))
			return Fail(m_Cancelled.load(std::memory_order_relaxed) ? ProbeBakeState::Cancelled : ProbeBakeState::Failed, error);

		auto asset = ProbeVolumeAsset::Create(m_OutputPath);
		asset->SetData(std::move(m_Data));
		if (!asset->IsValid())
			return Fail(ProbeBakeState::Failed, asset->GetStatus());
		if (m_Scene != nullptr)
		{
			auto manager = m_Scene->GetEntityManager();
			if (manager != nullptr)
			{
				manager->Remove<ProbeVolumeAsset>(m_OutputPath);
				manager->Add(asset);
			}
		}
		m_Volume->SetAsset(asset);
		m_Statistics.ContentHash = asset->GetContentHash();
		m_Statistics.ElapsedSeconds = m_ElapsedSeconds;
		m_State.store(ProbeBakeState::Integrated, std::memory_order_relaxed);
		return true;
	}

	float ProbeBakeJob::GetProgress() const
	{
		if (m_Placement.UniqueProbes.empty())
			return m_State.load(std::memory_order_relaxed) >= ProbeBakeState::Completed ? 1.0f : 0.0f;
		return std::min(1.0f, static_cast<float>(m_CompletedProbes.load(std::memory_order_relaxed))
			/ m_Placement.UniqueProbes.size());
	}

	double ProbeBakeJob::GetElapsedSeconds() const
	{
		return m_State.load(std::memory_order_relaxed) == ProbeBakeState::Running
			? std::chrono::duration<double>(std::chrono::steady_clock::now() - m_StartTime).count() : m_ElapsedSeconds;
	}

	bool ProbeBakeJob::Fail(ProbeBakeState state, const std::string &error)
	{
		m_Error = error;
		m_State.store(state, std::memory_order_relaxed);
		return false;
	}
#endif
}
