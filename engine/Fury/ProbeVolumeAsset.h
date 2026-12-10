#ifndef _FURY_PROBE_VOLUME_ASSET_H_
#define _FURY_PROBE_VOLUME_ASSET_H_

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "Fury/Entity.h"
#include "Fury/ProbePlacement.h"
#include "Fury/SH9.h"

namespace fury
{
	class ProbeVolumeRHIGeneration;
	struct ProbeVolumeData;
	struct ProbeVolumeDebugGeometry;

	struct ProbeVolumeGPUState
	{
		std::shared_ptr<const ProbeVolumeData> Data;
		std::shared_ptr<const ProbeVolumeRHIGeneration> Generation;
		std::string Error;
		bool UploadQueued = false;
		std::mutex Mutex;

		// Render thread only. Lazy static geometry for debug modes 5 through 9.
		std::array<std::shared_ptr<const ProbeVolumeDebugGeometry>, 5> DebugGeometry;
	};

	constexpr std::uint32_t ProbeVolumeFormatVersion = 1;
	constexpr std::uint32_t ProbeVolumeBakerVersion = 1;
	constexpr std::uint32_t ProbeVolumeSHLayoutVersion = 1;
	constexpr std::uint32_t ProbeVolumeHashVersion = 1;

	enum class ProbeFingerprint : std::uint32_t
	{
		Geometry = 0,
		Transforms,
		Materials,
		Lights,
		Placement,
		Quality,
		Count
	};

	struct ProbeVolumeBakeSettings
	{
		std::uint32_t Samples = 256;
		std::uint32_t Bounces = 2;
		std::uint32_t DilationIterations = 1;
		float NormalBias = 25.0f;
		bool SkyOcclusion = true;
	};

	struct ProbeVolumeData
	{
		ProbePlacementResult Placement;
		ProbeVolumeBakeSettings Settings;
		std::vector<SH9RGB> StaticSH;
		std::vector<float> OriginalValidity;
		std::vector<SH9Scalar> SkyVisibility;
		std::array<std::string, static_cast<std::size_t>(ProbeFingerprint::Count)> Fingerprints{};
		std::uint32_t InvalidProbeCount = 0;
		std::string ContentHash;
	};

	FURY_API bool EncodeProbeVolume(ProbeVolumeData &data, std::vector<unsigned char> &bytes,
		std::string &error);

	FURY_API bool DecodeProbeVolume(const std::vector<unsigned char> &bytes, ProbeVolumeData &data,
		std::string &error);

	FURY_API bool WriteProbeVolumeAtomic(const std::string &path, ProbeVolumeData &data,
		std::string &error, const std::function<bool()> &isCancelled = nullptr);

	class FURY_API ProbeVolumeAsset : public Entity
	{
	public:
		using Ptr = std::shared_ptr<ProbeVolumeAsset>;

		static Ptr Create(const std::string &path = std::string());
		static Ptr Resolve(const std::string &path);

		explicit ProbeVolumeAsset(const std::string &path = std::string());

		std::string GetPath() const override { return m_FilePath; }
		void SetPath(const std::string &path);

		bool Load();
		bool LoadFromBytes(const std::vector<unsigned char> &bytes);
		bool IsValid() const { return m_Valid; }
		const std::string &GetStatus() const { return m_Status; }
		const std::string &GetContentHash() const { return m_ContentHash; }
		const ProbeVolumeData &GetData() const { return m_Data; }
		std::shared_ptr<ProbeVolumeGPUState> GetGPUState();

		void SetData(ProbeVolumeData &&data);

	private:
		std::string m_FilePath;
		ProbeVolumeData m_Data;
		std::shared_ptr<ProbeVolumeGPUState> m_GPUState;
		std::string m_Status = "unloaded";
		std::string m_ContentHash;
		bool m_Valid = false;
	};
}

#endif // _FURY_PROBE_VOLUME_ASSET_H_
