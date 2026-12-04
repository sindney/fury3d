#ifndef _FURY_TEXTURE_PAYLOAD_H_
#define _FURY_TEXTURE_PAYLOAD_H_

#include <cstdint>
#include <string>
#include <vector>

#include "Fury/EnumUtil.h"
#include "Macros.h"

namespace fury
{
	struct TexturePayloadLevel
	{
		uint32_t width = 0;
		uint32_t height = 0;
		uint64_t sourceOffset = 0;
		std::vector<unsigned char> bytes;
	};

	struct TexturePayload
	{
		TextureFormat format = TextureFormat::UNKNOW;
		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t channels = 0;
		bool cooked = false;
		std::vector<TexturePayloadLevel> levels;
		std::string error;

		bool Valid() const { return format != TextureFormat::UNKNOW && !levels.empty() && error.empty(); }
	};

	struct Ktx2StreamLevel
	{
		uint64_t sourceOffset = 0;
		uint64_t sourceSize = 0;
		uint32_t width = 0;
		uint32_t height = 0;
		uint64_t residentBytes = 0;
	};

	struct Ktx2StreamInfo
	{
		TextureFormat format = TextureFormat::UNKNOW;
		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t baseLevel = 0;
		std::vector<Ktx2StreamLevel> levels;
		std::vector<uint64_t> prefixResidentBytes;
		std::string error;

		bool Valid() const { return format != TextureFormat::UNKNOW && !levels.empty() && error.empty(); }
	};

	FURY_API TexturePayload DecodeTexturePayload(const std::vector<unsigned char>& bytes, bool srgb, bool generateMips);
	FURY_API Ktx2StreamInfo InspectKtx2Stream(const unsigned char* header, size_t headerSize,
		uint64_t fileSize, uint32_t baseTextureSize = 64);
	FURY_API uint64_t ExpectedTextureLevelBytes(TextureFormat format, uint32_t width, uint32_t height);
}

#endif // _FURY_TEXTURE_PAYLOAD_H_
