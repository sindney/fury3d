#include "Fury/ProbeVolumeRHI.h"

#include <algorithm>
#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Fury/RHI/RHIDevice.h"
#include "Fury/RenderThread.h"

namespace fury
{
	namespace
	{
		struct ProbeKeyHash
		{
			std::size_t operator()(const ProbeKey &key) const
			{
				std::uint64_t hash = static_cast<std::uint32_t>(key.X);
				hash = hash * 1000003ull ^ static_cast<std::uint32_t>(key.Y);
				hash = hash * 1000003ull ^ static_cast<std::uint32_t>(key.Z);
				return static_cast<std::size_t>(hash ^ (hash >> 32));
			}
		};

		std::uint32_t Pow3(std::uint32_t level)
		{
			std::uint32_t value = 1;
			for (std::uint32_t i = 0; i < level; ++i)
				value *= 3;
			return value;
		}

		float ComponentOf(const Vector4 &value, std::uint32_t component)
		{
			return component == 0 ? value.x : (component == 1 ? value.y : (component == 2 ? value.z : value.w));
		}

		RHITextureRef CreateVolumeTexture(const std::string &name, TextureFormat format, FilterMode filter,
			std::uint32_t width, std::uint32_t height, std::uint32_t depth)
		{
			RHITextureDesc desc;
			desc.Name = name;
			desc.Type = TextureType::TEXTURE_3D;
			desc.Format = format;
			desc.Width = static_cast<int>(width);
			desc.Height = static_cast<int>(height);
			desc.Depth = static_cast<int>(depth);
			desc.MipLevels = 1;
			desc.Sampler.Filter = filter;
			desc.Sampler.Wrap = WrapMode::CLAMP_TO_EDGE;
			return GRHIDevice->CreateTexture(desc);
		}
	}

	ProbeVolumeRHIGeneration::~ProbeVolumeRHIGeneration()
	{
		// Native handles die on the render thread (direct-exec there or when
		// no thread runs); the game thread only drops its packet reference.
		std::vector<RHITextureRef> textures;
		textures.reserve(m_StaticAtlases.size() + m_SkyAtlases.size() + 1);
		for (RHITextureRef &texture : m_StaticAtlases)
			textures.push_back(std::move(texture));
		for (RHITextureRef &texture : m_SkyAtlases)
			textures.push_back(std::move(texture));
		textures.push_back(std::move(m_Indirection));
		RenderThread::Get().EnqueueJob([textures = std::move(textures)]() mutable { textures.clear(); });
	}

	ProbeVolumeRHIGeneration::Ptr ProbeVolumeRHIGeneration::Upload(const ProbeVolumeData &data, std::string &error)
	{
		FURY_RHI_THREAD_GUARD();
		error.clear();
		if (GRHIDevice == nullptr)
		{
			error = "probe volume upload requires an RHI device";
			return nullptr;
		}
		const ProbePlacementResult &placement = data.Placement;
		if (!placement)
		{
			error = "probe volume placement failed: " + placement.Error;
			return nullptr;
		}

		const std::size_t brickCount = placement.Bricks.size();
		const std::size_t probeCount = placement.UniqueProbes.size();
		if (brickCount == 0 || probeCount == 0 || brickCount > 0xffffffffu || probeCount > 0xffffffffu)
		{
			error = "probe volume has an invalid brick or probe count";
			return nullptr;
		}
		const bool hasSky = data.Settings.SkyOcclusion;
		if (data.StaticSH.size() != probeCount || data.OriginalValidity.size() != probeCount
			|| data.SkyVisibility.size() != (hasSky ? probeCount : 0))
		{
			error = "probe volume payload sizes do not match the unique probe count";
			return nullptr;
		}

		const std::uint64_t tileCount = static_cast<std::uint64_t>(placement.AtlasTiles[0])
			* placement.AtlasTiles[1] * placement.AtlasTiles[2];
		if (placement.AtlasTiles[0] == 0 || placement.AtlasTiles[1] == 0 || placement.AtlasTiles[2] == 0
			|| tileCount < brickCount)
		{
			error = "probe atlas tile grid does not cover every brick";
			return nullptr;
		}
		std::array<std::uint32_t, 3> atlasDimensions{};
		for (int axis = 0; axis < 3; ++axis)
			atlasDimensions[axis] = placement.AtlasTiles[axis] * ProbeVolumeBrickTileSize;

		const std::uint64_t indirectionCount = static_cast<std::uint64_t>(placement.IndirectionDimensions[0])
			* placement.IndirectionDimensions[1] * placement.IndirectionDimensions[2];
		if (placement.IndirectionDimensions[0] <= 0 || placement.IndirectionDimensions[1] <= 0
			|| placement.IndirectionDimensions[2] <= 0 || indirectionCount != placement.Indirection.size())
		{
			error = "probe indirection grid does not match its cell table";
			return nullptr;
		}

		const RHICapabilities &caps = GRHIDevice->GetCapabilities();
		if (!caps.SupportsTexture3D)
		{
			error = "RHI backend does not support 3D textures";
			return nullptr;
		}
		if (caps.MaxTextureSize > 0)
		{
			for (int axis = 0; axis < 3; ++axis)
			{
				if (atlasDimensions[axis] > static_cast<std::uint32_t>(caps.MaxTextureSize)
					|| placement.IndirectionDimensions[axis] > caps.MaxTextureSize)
				{
					error = "probe atlas or indirection exceeds the device 3D texture limit";
					return nullptr;
				}
			}
		}

		std::unique_ptr<ProbeVolumeRHIGeneration> generation(new ProbeVolumeRHIGeneration());
		ProbeVolumeGPULayout &layout = generation->m_Layout;
		layout.BoundsMin = placement.BoundsMin;
		layout.BoundsMax = placement.BoundsMax;
		layout.GlobalOrigin = placement.GlobalOrigin;
		layout.MinSpacing = placement.MinSpacing;
		layout.LevelCount = placement.LevelCount;
		layout.AtlasTiles = placement.AtlasTiles;
		layout.AtlasDimensions = atlasDimensions;
		layout.IndirectionDimensions = placement.IndirectionDimensions;
		layout.BrickCount = static_cast<std::uint32_t>(brickCount);
		layout.ProbeCount = static_cast<std::uint32_t>(probeCount);
		layout.HasSky = hasSky;

		// Brick tiles hold one texel per probe; boundary probes are shared
		// between bricks and deduplicated through the unique probe table.
		std::unordered_map<ProbeKey, std::uint32_t, ProbeKeyHash> probeIndex;
		probeIndex.reserve(probeCount * 2);
		for (std::uint32_t i = 0; i < probeCount; ++i)
			probeIndex.emplace(placement.UniqueProbes[i], i);

		const std::uint32_t tilesX = placement.AtlasTiles[0];
		const std::uint32_t tilesY = placement.AtlasTiles[1];
		const std::size_t atlasVoxels = static_cast<std::size_t>(atlasDimensions[0])
			* atlasDimensions[1] * atlasDimensions[2];
		std::vector<float> staging(atlasVoxels * 4);

		// fillChannel: flat channel -> float for one probe.
		auto fillAtlases = [&](RHITextureRef *textures, std::uint32_t count, std::uint32_t channels,
			const char *name, const std::function<float(std::uint32_t, std::uint32_t)> &channelValue) -> bool {
			for (std::uint32_t t = 0; t < count; ++t)
			{
				std::fill(staging.begin(), staging.end(), 0.0f);
				for (const ProbeBrick &brick : placement.Bricks)
				{
					if (brick.AtlasTile >= brickCount || brick.Level >= placement.LevelCount)
					{
						error = "probe brick atlas tile or level is out of range";
						return false;
					}
					const std::uint32_t stride = Pow3(brick.Level);
					const std::uint32_t originX = (brick.AtlasTile % tilesX) * ProbeVolumeBrickTileSize;
					const std::uint32_t originY = ((brick.AtlasTile / tilesX) % tilesY) * ProbeVolumeBrickTileSize;
					const std::uint32_t originZ = (brick.AtlasTile / (tilesX * tilesY)) * ProbeVolumeBrickTileSize;
					for (std::uint32_t z = 0; z < ProbeVolumeBrickTileSize; ++z)
						for (std::uint32_t y = 0; y < ProbeVolumeBrickTileSize; ++y)
							for (std::uint32_t x = 0; x < ProbeVolumeBrickTileSize; ++x)
							{
								const ProbeKey key = { brick.Origin.X + static_cast<std::int32_t>(x * stride),
									brick.Origin.Y + static_cast<std::int32_t>(y * stride),
									brick.Origin.Z + static_cast<std::int32_t>(z * stride) };
								const auto it = probeIndex.find(key);
								if (it == probeIndex.end())
								{
									error = "probe brick references a key outside the unique probe table";
									return false;
								}
								const std::size_t voxel = ((static_cast<std::size_t>(originZ + z) * atlasDimensions[1])
									+ originY + y) * atlasDimensions[0] + originX + x;
								float *texel = staging.data() + voxel * 4;
								for (std::uint32_t c = 0; c < 4; ++c)
								{
									const std::uint32_t channel = t * 4 + c;
									if (channel < channels)
										texel[c] = channelValue(it->second, channel);
								}
							}
				}
				RHITextureRef texture = CreateVolumeTexture(name + std::to_string(t), TextureFormat::RGBA16F,
					FilterMode::LINEAR, atlasDimensions[0], atlasDimensions[1], atlasDimensions[2]);
				if (texture == nullptr)
				{
					error = "probe atlas texture creation failed";
					return false;
				}
				GRHIDevice->UpdateTextureFloat32(texture, staging.data(), staging.size(), 0, -1);
				textures[t] = std::move(texture);
			}
			return true;
		};

		if (!fillAtlases(generation->m_StaticAtlases.data(), ProbeVolumeStaticAtlasCount,
			ProbeVolumeValidityChannel + 1, "ProbeStaticSH",
			[&data](std::uint32_t probe, std::uint32_t channel) {
				if (channel < ProbeVolumeValidityChannel)
					return ComponentOf(data.StaticSH[probe].Coefficients[channel / 3], channel % 3);
				return data.OriginalValidity[probe];
			}))
			return nullptr;

		if (hasSky)
		{
			if (!fillAtlases(generation->m_SkyAtlases.data(), ProbeVolumeSkyAtlasCount,
				ProbeVolumeSHCoefficientCount, "ProbeSkySH",
				[&data](std::uint32_t probe, std::uint32_t channel) {
					return data.SkyVisibility[probe].Coefficients[channel];
				}))
				return nullptr;
		}
		else
		{
			// Fixed sampler contract: disabled sky still binds zero 3D dummies.
			const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			for (std::uint32_t t = 0; t < ProbeVolumeSkyAtlasCount; ++t)
			{
				RHITextureRef texture = CreateVolumeTexture("ProbeSkySH" + std::to_string(t), TextureFormat::RGBA16F,
					FilterMode::LINEAR, 1, 1, 1);
				if (texture == nullptr)
				{
					error = "probe sky dummy texture creation failed";
					return nullptr;
				}
				GRHIDevice->UpdateTextureFloat32(texture, zero, 4, 0, -1);
				generation->m_SkyAtlases[t] = std::move(texture);
			}
		}

		std::vector<float> indirection(placement.Indirection.size() * 4);
		for (std::size_t i = 0; i < placement.Indirection.size(); ++i)
		{
			const ProbeIndirectionCell &cell = placement.Indirection[i];
			if (cell.AtlasTile >= brickCount || cell.Level >= placement.LevelCount)
			{
				error = "probe indirection references an invalid brick";
				return nullptr;
			}
			indirection[i * 4 + ProbeVolumeIndirectionTileChannel] = static_cast<float>(cell.AtlasTile);
			indirection[i * 4 + ProbeVolumeIndirectionLevelChannel] = static_cast<float>(cell.Level);
		}
		generation->m_Indirection = CreateVolumeTexture("ProbeIndirection", TextureFormat::RGBA32F,
			FilterMode::NEAREST, placement.IndirectionDimensions[0], placement.IndirectionDimensions[1],
			placement.IndirectionDimensions[2]);
		if (generation->m_Indirection == nullptr)
		{
			error = "probe indirection texture creation failed";
			return nullptr;
		}
		GRHIDevice->UpdateTextureFloat32(generation->m_Indirection, indirection.data(), indirection.size(), 0, -1);

		return Ptr(std::move(generation));
	}
}
