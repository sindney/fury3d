#ifndef _FURY_PROBE_VOLUME_RHI_H_
#define _FURY_PROBE_VOLUME_RHI_H_

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "Fury/ProbeVolumeAsset.h"
#include "Fury/RHI/RHITypes.h"

namespace fury
{
	constexpr std::uint32_t ProbeVolumeStaticAtlasCount = 7;
	constexpr std::uint32_t ProbeVolumeSkyAtlasCount = 3;
	constexpr std::uint32_t ProbeVolumeBrickTileSize = 4;
	constexpr std::uint32_t ProbeVolumeSHCoefficientCount = 9;

	// Static atlas channel map: flat channel c lives in atlas (c >> 2),
	// component (c & 3). Channels 0..26 are the SH9RGB coefficients
	// (coefficient c / 3, color channel c % 3); channel 27 is original
	// validity. Sky atlas flat channel c is the scalar sky SH9 coefficient;
	// channels 9..11 are zero.
	constexpr std::uint32_t ProbeVolumeValidityChannel = 27;

	// Indirection texel map: R = atlas tile index as float, G = brick level
	// as float, B/A = 0. NEAREST sampling only.
	constexpr std::uint32_t ProbeVolumeIndirectionTileChannel = 0;
	constexpr std::uint32_t ProbeVolumeIndirectionLevelChannel = 1;

	// Shader-facing layout of one uploaded probe volume generation.
	struct ProbeVolumeGPULayout
	{
		Vector4 BoundsMin = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
		Vector4 BoundsMax = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
		ProbeKey GlobalOrigin;
		float MinSpacing = 0.0f;
		std::uint32_t LevelCount = 0;
		std::array<std::uint32_t, 3> AtlasTiles{};
		std::array<std::uint32_t, 3> AtlasDimensions{};
		std::array<std::int32_t, 3> IndirectionDimensions{};
		std::uint32_t BrickCount = 0;
		std::uint32_t ProbeCount = 0;
		bool HasSky = false;
	};

	// Immutable GPU copy of one baked probe volume: seven static RGBA16F 3D
	// atlases (27 SH channels + original validity), three sky RGBA16F 3D
	// atlases (1x1x1 zero dummies when the bake had no sky occlusion), and
	// one RGBA32F nearest indirection 3D texture. Shared by value between
	// the game thread and in-flight frame packets; native handles retire on
	// the render thread when the last reference drops.
	class FURY_API ProbeVolumeRHIGeneration
	{
	public:
		using Ptr = std::shared_ptr<const ProbeVolumeRHIGeneration>;

		// Uploads a complete generation through GRHIDevice; must run on the
		// RHI-owning thread. Returns nullptr with error set on any failure;
		// a partial generation is never published.
		static Ptr Upload(const ProbeVolumeData &data, std::string &error);

		~ProbeVolumeRHIGeneration();

		const ProbeVolumeGPULayout &GetLayout() const { return m_Layout; }
		const std::array<RHITextureRef, ProbeVolumeStaticAtlasCount> &GetStaticAtlases() const { return m_StaticAtlases; }
		const std::array<RHITextureRef, ProbeVolumeSkyAtlasCount> &GetSkyAtlases() const { return m_SkyAtlases; }
		const RHITextureRef &GetIndirectionTexture() const { return m_Indirection; }

	private:
		ProbeVolumeRHIGeneration() = default;

		ProbeVolumeGPULayout m_Layout;
		std::array<RHITextureRef, ProbeVolumeStaticAtlasCount> m_StaticAtlases;
		std::array<RHITextureRef, ProbeVolumeSkyAtlasCount> m_SkyAtlases;
		RHITextureRef m_Indirection;
	};
}

#endif // _FURY_PROBE_VOLUME_RHI_H_
