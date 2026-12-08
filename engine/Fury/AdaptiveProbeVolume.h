#ifndef _FURY_ADAPTIVE_PROBE_VOLUME_H_
#define _FURY_ADAPTIVE_PROBE_VOLUME_H_

#include <cstdint>
#include <string>

#include "Fury/BoxBounds.h"
#include "Fury/Component.h"
#include "Fury/ProbeVolumeAsset.h"

namespace fury
{
	class ProbeBakeJob;

	class FURY_API AdaptiveProbeVolume : public Component
	{
	public:
		using Ptr = std::shared_ptr<AdaptiveProbeVolume>;

		static Ptr Create();
		AdaptiveProbeVolume();

		void Serialize(Archive &ar) override;
		Component::Ptr Clone() const override;

		bool GetEnabled() const { return m_Enabled; }
		void SetEnabled(bool value) { m_Enabled = value; }
		const BoxBounds &GetBounds() const { return m_Bounds; }
		void SetBounds(const BoxBounds &bounds);
		BoxBounds GetWorldBounds() const;
		int GetOverlapPriority() const { return m_OverlapPriority; }
		void SetOverlapPriority(int value) { m_OverlapPriority = value; }
		float GetMinSpacing() const { return m_MinSpacing; }
		void SetMinSpacing(float value);
		float GetMaxSpacing() const { return m_MaxSpacing; }
		void SetMaxSpacing(float value);
		std::uint32_t GetSamples() const { return m_Samples; }
		void SetSamples(std::uint32_t value);
		std::uint32_t GetBounces() const { return m_Bounces; }
		void SetBounces(std::uint32_t value);
		std::uint32_t GetDilationIterations() const { return m_DilationIterations; }
		void SetDilationIterations(std::uint32_t value);
		float GetNormalBias() const { return m_NormalBias; }
		void SetNormalBias(float value);
		bool GetSkyOcclusion() const { return m_SkyOcclusion; }
		void SetSkyOcclusion(bool value);
		const std::string &GetAssetPath() const { return m_AssetPath; }
		void SetAssetPath(const std::string &path);

		std::shared_ptr<ProbeVolumeAsset> GetAsset();
		void SetAsset(const std::shared_ptr<ProbeVolumeAsset> &asset);
		std::string GetRuntimeStatus();
		ProbeVolumeBakeSettings GetBakeSettings() const;
		void RefreshStaleness();
		std::uint32_t GetStaleMask() const { return m_StaleMask; }
		void MarkStale(ProbeFingerprint category);
		void ClearStale() { m_StaleMask = 0; }
		unsigned int GetDebugMode() const { return m_DebugMode; }
		void SetDebugMode(unsigned int value) { m_DebugMode = value; }
		const std::shared_ptr<ProbeBakeJob> &GetPreviewJob() const { return m_PreviewJob; }
		void SetPreviewJob(const std::shared_ptr<ProbeBakeJob> &job) { m_PreviewJob = job; }
		const std::shared_ptr<ProbeBakeJob> &GetActiveBakeJob() const { return m_ActiveBakeJob; }
		void SetActiveBakeJob(const std::shared_ptr<ProbeBakeJob> &job) { m_ActiveBakeJob = job; }

	protected:
		void OnAttaching(const std::shared_ptr<SceneNode> &node) override;
		void OnDetaching(const std::shared_ptr<SceneNode> &node) override;

	private:
		void ResetRuntime();
		void EnsureTransformSubscription();
		void OnOwnerTransformChanged(const std::shared_ptr<SceneNode> &node);

		bool m_Enabled = true;
		BoxBounds m_Bounds = BoxBounds(Vector4(-500.0f, -500.0f, -500.0f), Vector4(500.0f, 500.0f, 500.0f));
		int m_OverlapPriority = 0;
		float m_MinSpacing = 100.0f;
		float m_MaxSpacing = 900.0f;
		std::uint32_t m_Samples = 256;
		std::uint32_t m_Bounces = 2;
		std::uint32_t m_DilationIterations = 1;
		float m_NormalBias = 25.0f;
		bool m_SkyOcclusion = true;
		std::string m_AssetPath;
		unsigned int m_DebugMode = 0;
		std::shared_ptr<ProbeVolumeAsset> m_Asset;
		bool m_LoadAttempted = false;
		std::uint32_t m_StaleMask = 0;
		std::shared_ptr<ProbeBakeJob> m_PreviewJob;
		std::shared_ptr<ProbeBakeJob> m_ActiveBakeJob;
		std::size_t m_TransformSignalKey = 0;
	};
}

#endif // _FURY_ADAPTIVE_PROBE_VOLUME_H_
