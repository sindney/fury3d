#include "TexturePayload.h"

#include <algorithm>
#include <cstring>

#include "Fury/Ktx2Loader.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#include "stb_image.h"

namespace
{
	fury::TexturePayloadLevel NextMip(const fury::TexturePayloadLevel& source, uint32_t channels)
	{
		fury::TexturePayloadLevel out;
		out.width = std::max(1u, source.width / 2);
		out.height = std::max(1u, source.height / 2);
		out.bytes.resize((size_t)out.width * out.height * channels);
		for (uint32_t y = 0; y < out.height; ++y)
		{
			for (uint32_t x = 0; x < out.width; ++x)
			{
				for (uint32_t channel = 0; channel < channels; ++channel)
				{
					unsigned int sum = 0;
					for (uint32_t dy = 0; dy < 2; ++dy)
					{
						for (uint32_t dx = 0; dx < 2; ++dx)
						{
							uint32_t sx = std::min(source.width - 1, x * 2 + dx);
							uint32_t sy = std::min(source.height - 1, y * 2 + dy);
							sum += source.bytes[((size_t)sy * source.width + sx) * channels + channel];
						}
					}
					out.bytes[((size_t)y * out.width + x) * channels + channel] = (unsigned char)((sum + 2) / 4);
				}
			}
		}
		return out;
	}
}

namespace fury
{
	uint64_t ExpectedTextureLevelBytes(TextureFormat format, uint32_t width, uint32_t height)
	{
		width = std::max(1u, width);
		height = std::max(1u, height);
		if (EnumUtil::TextureFormatIsCompressed(format))
		{
			uint64_t blockBytes = format == TextureFormat::BC1_UNORM || format == TextureFormat::BC1_SRGB ? 8 : 16;
			return ((width + 3ull) / 4) * ((height + 3ull) / 4) * blockBytes;
		}
		switch (format)
		{
		case TextureFormat::R8: return (uint64_t)width * height;
		case TextureFormat::RG8: return (uint64_t)width * height * 2;
		case TextureFormat::RGB8:
		case TextureFormat::SRGB8: return (uint64_t)width * height * 3;
		case TextureFormat::RGBA8:
		case TextureFormat::SRGB8_ALPHA8:
		case TextureFormat::SRGB_ALPHA: return (uint64_t)width * height * 4;
		case TextureFormat::RGBA16F: return (uint64_t)width * height * 8;
		default: return 0;
		}
	}

	Ktx2StreamInfo InspectKtx2Stream(const unsigned char* header, size_t headerSize,
		uint64_t fileSize, uint32_t baseTextureSize)
	{
		Ktx2StreamInfo out;
		Ktx2Image image = Ktx2Loader::ParseHeader(header, headerSize, fileSize);
		if (!image.m_Valid)
		{
			out.error = image.m_Error;
			return out;
		}
		out.format = EnumUtil::TextureFormatFromVkFormat(image.m_VkFormat);
		if (out.format == TextureFormat::UNKNOW)
		{
			out.error = "KTX2 format has no engine mapping";
			return out;
		}
		out.width = image.m_Width;
		out.height = image.m_Height;
		out.baseLevel = (uint32_t)image.m_Levels.size() - 1;
		for (size_t i = 0; i < image.m_Levels.size(); ++i)
		{
			const Ktx2Image::Level& source = image.m_Levels[i];
			uint64_t expected = ExpectedTextureLevelBytes(out.format, source.width, source.height);
			if (expected == 0 || source.length != expected)
			{
				out.levels.clear();
				out.error = "KTX2 level " + std::to_string(i) + " byte length mismatch";
				return out;
			}
			Ktx2StreamLevel level;
			level.sourceOffset = source.offset;
			level.sourceSize = source.length;
			level.width = source.width;
			level.height = source.height;
			level.residentBytes = expected;
			out.levels.push_back(level);
			if (std::max(source.width, source.height) <= std::max(1u, baseTextureSize))
			{
				out.baseLevel = (uint32_t)i;
				break;
			}
		}
		if (out.levels.size() != image.m_Levels.size())
		{
			for (size_t i = out.levels.size(); i < image.m_Levels.size(); ++i)
			{
				const Ktx2Image::Level& source = image.m_Levels[i];
				uint64_t expected = ExpectedTextureLevelBytes(out.format, source.width, source.height);
				if (expected == 0 || source.length != expected)
				{
					out.levels.clear();
					out.error = "KTX2 level " + std::to_string(i) + " byte length mismatch";
					return out;
				}
				Ktx2StreamLevel level;
				level.sourceOffset = source.offset;
				level.sourceSize = source.length;
				level.width = source.width;
				level.height = source.height;
				level.residentBytes = expected;
				out.levels.push_back(level);
			}
		}
		out.prefixResidentBytes.resize(out.levels.size(), 0);
		uint64_t prefix = 0;
		for (size_t i = out.levels.size(); i-- > 0;)
		{
			prefix += out.levels[i].residentBytes;
			out.prefixResidentBytes[i] = prefix;
		}
		return out;
	}

	TexturePayload DecodeTexturePayload(const std::vector<unsigned char>& bytes, bool srgb, bool generateMips)
	{
		TexturePayload out;
		if (Ktx2Loader::Sniff(bytes.data(), bytes.size()))
		{
			Ktx2Image image = Ktx2Loader::Parse(bytes.data(), bytes.size());
			if (!image.m_Valid)
			{
				out.error = image.m_Error;
				return out;
			}
			out.format = EnumUtil::TextureFormatFromVkFormat(image.m_VkFormat);
			out.width = image.m_Width;
			out.height = image.m_Height;
			out.cooked = true;
			for (const Ktx2Image::Level& source : image.m_Levels)
			{
				if (source.length != ExpectedTextureLevelBytes(out.format, source.width, source.height))
				{
					out.levels.clear();
					out.format = TextureFormat::UNKNOW;
					out.error = "KTX2 level byte length mismatch";
					return out;
				}
				TexturePayloadLevel level;
				level.width = source.width;
				level.height = source.height;
				level.sourceOffset = source.offset;
				level.bytes.assign(bytes.begin() + source.offset, bytes.begin() + source.offset + source.length);
				out.levels.push_back(std::move(level));
			}
			return out;
		}

		int width = 0;
		int height = 0;
		int channels = 0;
		unsigned char* decoded = stbi_load_from_memory(bytes.data(), (int)bytes.size(), &width, &height, &channels, 0);
		if (!decoded || width <= 0 || height <= 0 || (channels != 3 && channels != 4))
		{
			if (decoded)
				stbi_image_free(decoded);
			out.error = "ordinary image decode failed or has unsupported channels";
			return out;
		}
		out.width = (uint32_t)width;
		out.height = (uint32_t)height;
		out.channels = (uint32_t)channels;
		out.format = channels == 3 ? (srgb ? TextureFormat::SRGB8 : TextureFormat::RGB8) :
			(srgb ? TextureFormat::SRGB8_ALPHA8 : TextureFormat::RGBA8);
		TexturePayloadLevel base;
		base.width = out.width;
		base.height = out.height;
		base.bytes.assign(decoded, decoded + (size_t)width * height * channels);
		stbi_image_free(decoded);
		out.levels.push_back(std::move(base));
		if (generateMips)
		{
			while (out.levels.back().width > 1 || out.levels.back().height > 1)
				out.levels.push_back(NextMip(out.levels.back(), out.channels));
		}
		return out;
	}
}
