#include "Fury/AdaptiveProbeVolume.h"

#include "Fury/Archive.h"
#include "Fury/HashUtil.h"
#include "Fury/ProbeBakeJob.h"
#include "Fury/Scene.h"
#include "Fury/SceneNode.h"

namespace fury
{
	AdaptiveProbeVolume::Ptr AdaptiveProbeVolume::Create()
	{
		return std::make_shared<AdaptiveProbeVolume>();
	}

	AdaptiveProbeVolume::AdaptiveProbeVolume()
	{
		m_TypeIndex = typeid(AdaptiveProbeVolume);
	}

	void AdaptiveProbeVolume::Serialize(Archive &ar)
	{
		ar << Optional("enabled", m_Enabled);
		ar << Optional("bounds", m_Bounds);
		ar << Optional("overlapPriority", m_OverlapPriority);
		ar << Optional("minSpacing", m_MinSpacing);
		ar << Optional("maxSpacing", m_MaxSpacing);
		ar << Optional("samples", m_Samples);
		ar << Optional("bounces", m_Bounces);
		ar << Optional("dilationIterations", m_DilationIterations);
		ar << Optional("normalBias", m_NormalBias);
		ar << Optional("skyOcclusion", m_SkyOcclusion);
		ar << OptionalPathReference<ProbeVolumeAsset>("asset", m_AssetPath);
		if (ar.IsLoading())
			ResetRuntime();
	}

	Component::Ptr AdaptiveProbeVolume::Clone() const
	{
		auto clone = Create();
		clone->m_Enabled = m_Enabled;
		clone->m_Bounds = m_Bounds;
		clone->m_OverlapPriority = m_OverlapPriority;
		clone->m_MinSpacing = m_MinSpacing;
		clone->m_MaxSpacing = m_MaxSpacing;
		clone->m_Samples = m_Samples;
		clone->m_Bounces = m_Bounces;
		clone->m_DilationIterations = m_DilationIterations;
		clone->m_NormalBias = m_NormalBias;
		clone->m_SkyOcclusion = m_SkyOcclusion;
		clone->m_AssetPath = m_AssetPath;
		return clone;
	}

	void AdaptiveProbeVolume::SetBounds(const BoxBounds &bounds)
	{
		m_Bounds = bounds;
		MarkStale(ProbeFingerprint::Placement);
	}

	BoxBounds AdaptiveProbeVolume::GetWorldBounds() const
	{
		if (auto owner = m_Owner.lock())
			return owner->GetWorldMatrix().Multiply(m_Bounds);
		return m_Bounds;
	}

	void AdaptiveProbeVolume::SetMinSpacing(float value)
	{
		m_MinSpacing = value;
		MarkStale(ProbeFingerprint::Placement);
	}

	void AdaptiveProbeVolume::SetMaxSpacing(float value)
	{
		m_MaxSpacing = value;
		MarkStale(ProbeFingerprint::Placement);
	}

	void AdaptiveProbeVolume::SetSamples(std::uint32_t value)
	{
		m_Samples = value;
		MarkStale(ProbeFingerprint::Quality);
	}

	void AdaptiveProbeVolume::SetBounces(std::uint32_t value)
	{
		m_Bounces = value;
		MarkStale(ProbeFingerprint::Quality);
	}

	void AdaptiveProbeVolume::SetDilationIterations(std::uint32_t value)
	{
		m_DilationIterations = value;
		MarkStale(ProbeFingerprint::Quality);
	}

	void AdaptiveProbeVolume::SetNormalBias(float value)
	{
		m_NormalBias = value;
		MarkStale(ProbeFingerprint::Quality);
	}

	void AdaptiveProbeVolume::SetSkyOcclusion(bool value)
	{
		m_SkyOcclusion = value;
		MarkStale(ProbeFingerprint::Quality);
	}

	void AdaptiveProbeVolume::SetAssetPath(const std::string &path)
	{
		if (m_AssetPath == path)
			return;
		m_AssetPath = path;
		ResetRuntime();
	}

	std::shared_ptr<ProbeVolumeAsset> AdaptiveProbeVolume::GetAsset()
	{
		EnsureTransformSubscription();
		if (!m_LoadAttempted)
		{
			m_LoadAttempted = true;
			m_Asset = ProbeVolumeAsset::Resolve(m_AssetPath);
			if (m_Asset != nullptr)
			{
				const BoxBounds world = GetWorldBounds();
				const ProbePlacementResult &baked = m_Asset->GetData().Placement;
				if ((world.GetMin() - baked.BoundsMin).SquareLength() > 1e-6f
					|| (world.GetMax() - baked.BoundsMax).SquareLength() > 1e-6f)
					MarkStale(ProbeFingerprint::Transforms);
			}
		}
		return m_Asset;
	}

	void AdaptiveProbeVolume::SetAsset(const std::shared_ptr<ProbeVolumeAsset> &asset)
	{
		EnsureTransformSubscription();
		m_Asset = asset;
		m_LoadAttempted = true;
		if (asset != nullptr && !asset->GetPath().empty())
			m_AssetPath = asset->GetPath();
		m_StaleMask = 0;
	}

	std::string AdaptiveProbeVolume::GetRuntimeStatus()
	{
		auto asset = GetAsset();
		if (asset != nullptr && asset->IsValid())
			return m_StaleMask == 0 ? "current" : "stale";
		if (m_AssetPath.empty())
			return "no probe asset";
		return "missing or invalid probe asset: " + m_AssetPath;
	}

	ProbeVolumeBakeSettings AdaptiveProbeVolume::GetBakeSettings() const
	{
		ProbeVolumeBakeSettings settings;
		settings.Samples = m_Samples;
		settings.Bounces = m_Bounces;
		settings.DilationIterations = m_DilationIterations;
		settings.NormalBias = m_NormalBias;
		settings.SkyOcclusion = m_SkyOcclusion;
		return settings;
	}

	void AdaptiveProbeVolume::RefreshStaleness()
	{
		auto asset = GetAsset();
		if (asset == nullptr || !asset->IsValid() || Scene::Active == nullptr)
			return;
		const ProbeVolumeBakeSettings bakeSettings = GetBakeSettings();
		ProbeSnapshotSettings settings;
		settings.PlacementHash = ComputeProbePlacementHash(*this, GetWorldBounds());
		settings.QualityHash = ComputeProbeQualityHash(bakeSettings);
		const ProbeSnapshot snapshot = GatherProbeSnapshot(*Scene::Active, settings);
		if (!snapshot)
		{
			MarkStale(ProbeFingerprint::Geometry);
			return;
		}
		m_StaleMask = 0;
		const std::uint64_t values[] = { snapshot.Fingerprints.Geometry, snapshot.Fingerprints.Transforms,
			snapshot.Fingerprints.Materials, snapshot.Fingerprints.Lights,
			snapshot.Fingerprints.Placement, snapshot.Fingerprints.Quality };
		for (std::size_t i = 0; i < 6; ++i)
		{
			const std::string hash = HashUtil::Sha1Hex(&values[i], sizeof(values[i]));
			if (asset->GetData().Fingerprints[i] != hash)
				MarkStale(static_cast<ProbeFingerprint>(i));
		}
	}

	void AdaptiveProbeVolume::MarkStale(ProbeFingerprint category)
	{
		m_StaleMask |= 1u << static_cast<std::uint32_t>(category);
	}

	void AdaptiveProbeVolume::OnAttaching(const std::shared_ptr<SceneNode> &node)
	{
		Component::OnAttaching(node);
	}

	void AdaptiveProbeVolume::EnsureTransformSubscription()
	{
		auto node = m_Owner.lock();
		if (node == nullptr || m_TransformSignalKey != 0)
			return;
		auto self = std::static_pointer_cast<AdaptiveProbeVolume>(node->GetComponent(typeid(AdaptiveProbeVolume)));
		if (self != nullptr)
			m_TransformSignalKey = node->OnTransformChange->Connect(self, &AdaptiveProbeVolume::OnOwnerTransformChanged);
	}

	void AdaptiveProbeVolume::OnDetaching(const std::shared_ptr<SceneNode> &node)
	{
		if (m_TransformSignalKey != 0)
		{
			node->OnTransformChange->Disconnect(m_TransformSignalKey);
			m_TransformSignalKey = 0;
		}
		ResetRuntime();
		Component::OnDetaching(node);
	}

	void AdaptiveProbeVolume::ResetRuntime()
	{
		if (m_ActiveBakeJob != nullptr)
		{
			m_ActiveBakeJob->Cancel();
#if !PLATFORM_EMSCRIPTEN
			m_ActiveBakeJob->Wait();
#endif
		}
		m_ActiveBakeJob.reset();
		m_PreviewJob.reset();
		m_Asset.reset();
		m_LoadAttempted = false;
		m_StaleMask = 0;
		m_DebugMode = 0;
	}

	void AdaptiveProbeVolume::OnOwnerTransformChanged(const std::shared_ptr<SceneNode> &node)
	{
		(void)node;
		if (m_Asset == nullptr || !m_Asset->IsValid())
			return;
		const BoxBounds world = GetWorldBounds();
		const ProbePlacementResult &baked = m_Asset->GetData().Placement;
		const bool changed = (world.GetMin() - baked.BoundsMin).SquareLength() > 1e-6f
			|| (world.GetMax() - baked.BoundsMax).SquareLength() > 1e-6f;
		const std::uint32_t mask = 1u << static_cast<std::uint32_t>(ProbeFingerprint::Transforms);
		if (changed)
			m_StaleMask |= mask;
		else
			m_StaleMask &= ~mask;
	}
}
