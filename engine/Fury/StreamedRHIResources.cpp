#include "StreamedRHIResources.h"

#include <algorithm>

#include "Fury/EnumUtil.h"

namespace
{
	uint64_t UncompressedBytes(fury::TextureFormat format, uint64_t pixels)
	{
		using namespace fury;
		switch (format)
		{
		case TextureFormat::R8: return pixels;
		case TextureFormat::R16:
		case TextureFormat::R16F:
		case TextureFormat::RG8:
		case TextureFormat::DEPTH16: return pixels * 2;
		case TextureFormat::R32F:
		case TextureFormat::R32UI:
		case TextureFormat::RG16:
		case TextureFormat::RG16F:
		case TextureFormat::RGB8:
		case TextureFormat::DEPTH24:
		case TextureFormat::DEPTH32F: return pixels * (format == TextureFormat::RGB8 ? 3 : 4);
		case TextureFormat::RG32F:
		case TextureFormat::RGB16:
		case TextureFormat::RGB16F:
		case TextureFormat::RGBA8:
		case TextureFormat::SRGB:
		case TextureFormat::SRGB8:
		case TextureFormat::SRGB_ALPHA:
		case TextureFormat::SRGB8_ALPHA8:
		case TextureFormat::DEPTH32F_STENCIL8:
		case TextureFormat::DEPTH24_STENCIL8: return pixels * (format == TextureFormat::RG32F ? 8 :
			(format == TextureFormat::RGB16 || format == TextureFormat::RGB16F ? 6 : 4));
		case TextureFormat::RGB32F: return pixels * 12;
		case TextureFormat::RGBA16:
		case TextureFormat::RGBA16F: return pixels * 8;
		case TextureFormat::RGBA32F: return pixels * 16;
		default: return 0;
		}
	}
}

namespace fury
{
	uint64_t EstimateStreamedTextureBytes(const RHITextureDesc& desc)
	{
		uint64_t total = 0;
		uint64_t layers = desc.Type == TextureType::TEXTURE_CUBE_MAP ? 6 : (uint64_t)std::max(1, desc.Depth);
		for (int mip = 0; mip < std::max(1, desc.MipLevels); ++mip)
		{
			uint64_t width = (uint64_t)std::max(1, desc.Width >> mip);
			uint64_t height = (uint64_t)std::max(1, desc.Height >> mip);
			uint64_t depth = desc.Type == TextureType::TEXTURE_3D ? (uint64_t)std::max(1, desc.Depth >> mip) : 1;
			if (EnumUtil::TextureFormatIsCompressed(desc.Format))
			{
				uint64_t blockBytes = desc.Format == TextureFormat::BC1_UNORM || desc.Format == TextureFormat::BC1_SRGB ? 8 : 16;
				total += ((width + 3) / 4) * ((height + 3) / 4) * depth * layers * blockBytes;
			}
			else
				total += UncompressedBytes(desc.Format, width * height * depth * layers);
		}
		return total;
	}

	StreamedRHIGeneration StreamedRHIResourceTable::Current(const std::string& key, uint32_t detail) const
	{
		auto asset = m_Generations.find(key);
		if (asset == m_Generations.end())
			return nullptr;
		auto level = asset->second.find(detail);
		return level == asset->second.end() ? nullptr : level->second;
	}

	std::vector<StreamedRHIGeneration> StreamedRHIResourceTable::Snapshot(const std::string& key) const
	{
		std::vector<StreamedRHIGeneration> out;
		auto asset = m_Generations.find(key);
		if (asset == m_Generations.end())
			return out;
		out.reserve(asset->second.size());
		for (const auto& [detail, generation] : asset->second)
			out.push_back(generation);
		return out;
	}

	StreamedRHIGeneration StreamedRHIResourceTable::Publish(const StreamedRHIGeneration& generation)
	{
		if (!generation)
			return nullptr;
		return PublishAt(generation->registration, generation->detail, generation);
	}

	StreamedRHIGeneration StreamedRHIResourceTable::PublishAt(const AssetStreamRegistration& registration,
		uint32_t detail, const StreamedRHIGeneration& generation)
	{
		if (!generation)
			return nullptr;
		StreamedRHIGeneration old = Remove(registration, detail);
		m_Generations[registration.key][detail] = generation;
		++m_Size;
		return old;
	}

	StreamedRHIGeneration StreamedRHIResourceTable::Remove(const AssetStreamRegistration& registration, uint32_t detail)
	{
		auto asset = m_Generations.find(registration.key);
		if (asset == m_Generations.end())
			return nullptr;
		auto level = asset->second.find(detail);
		if (level == asset->second.end())
			return nullptr;
		StreamedRHIGeneration old = level->second;
		if (old->registration.generation != registration.generation)
			return nullptr;
		asset->second.erase(level);
		--m_Size;
		if (asset->second.empty())
			m_Generations.erase(asset);
		return old;
	}

	std::vector<StreamedRHIGeneration> StreamedRHIResourceTable::RemoveAsset(const std::string& key)
	{
		std::vector<StreamedRHIGeneration> out;
		auto asset = m_Generations.find(key);
		if (asset == m_Generations.end())
			return out;
		for (const auto& [detail, generation] : asset->second)
			out.push_back(generation);
		m_Size -= asset->second.size();
		m_Generations.erase(asset);
		return out;
	}

	std::vector<StreamedRHIGeneration> StreamedRHIResourceTable::RemoveAll()
	{
		std::vector<StreamedRHIGeneration> out;
		out.reserve(m_Size);
		for (auto& [key, levels] : m_Generations)
			for (auto& [detail, generation] : levels)
				out.push_back(std::move(generation));
		m_Generations.clear();
		m_Size = 0;
		return out;
	}

	StreamedRHIRetirement::StreamedRHIRetirement()
		: m_Release([](StreamedRHIGeneration) {})
	{
	}

	void StreamedRHIRetirement::SetReleaseHandler(ReleaseHandler handler)
	{
		m_Release = std::move(handler);
	}

	void StreamedRHIRetirement::Retire(StreamedRHIGeneration generation, uint64_t currentFrame)
	{
		if (generation)
			m_Pending.push_back({ std::move(generation), currentFrame + 1 });
	}

	void StreamedRHIRetirement::CompleteFrame(uint64_t frame)
	{
		while (!m_Pending.empty() && m_Pending.front().readyFrame <= frame)
		{
			StreamedRHIGeneration generation = std::move(m_Pending.front().generation);
			m_Pending.pop_front();
			m_Release(std::move(generation));
		}
	}
}
