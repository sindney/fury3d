#include "Fury/TexturePayload.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace
{
	using namespace fury;

	int failures = 0;

	void Check(bool condition, const char* expression)
	{
		if (condition)
			return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	void WriteU32(std::vector<unsigned char>& bytes, size_t offset, uint32_t value)
	{
		for (size_t i = 0; i < 4; ++i)
			bytes[offset + i] = (unsigned char)(value >> (i * 8));
	}

	void WriteU64(std::vector<unsigned char>& bytes, size_t offset, uint64_t value)
	{
		for (size_t i = 0; i < 8; ++i)
			bytes[offset + i] = (unsigned char)(value >> (i * 8));
	}

	std::vector<unsigned char> MakeTga()
	{
		std::vector<unsigned char> bytes(18, 0);
		bytes[2] = 2;
		bytes[12] = 4;
		bytes[14] = 4;
		bytes[16] = 24;
		bytes[17] = 0x20;
		for (unsigned int y = 0; y < 4; ++y)
		{
			for (unsigned int x = 0; x < 4; ++x)
			{
				unsigned char value = y < 2 ? (x < 2 ? 40 : 80) : (x < 2 ? 120 : 160);
				for (int channel = 0; channel < 3; ++channel)
					bytes.push_back(value);
			}
		}
		return bytes;
	}

	std::vector<unsigned char> MakeKtx2(uint32_t vkFormat = 145)
	{
		const unsigned char identifier[12] = { 0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
		const uint64_t blockBytes = vkFormat == 131 || vkFormat == 132 ? 8 : 16;
		std::vector<unsigned char> bytes(128 + blockBytes * 2, 0);
		std::memcpy(bytes.data(), identifier, 12);
		WriteU32(bytes, 12, vkFormat);
		WriteU32(bytes, 16, 1);
		WriteU32(bytes, 20, 4);
		WriteU32(bytes, 24, 2);
		WriteU32(bytes, 36, 1);
		WriteU32(bytes, 40, 2);
		WriteU64(bytes, 80, 128 + blockBytes);
		WriteU64(bytes, 88, blockBytes);
		WriteU64(bytes, 96, blockBytes);
		WriteU64(bytes, 104, 128);
		WriteU64(bytes, 112, blockBytes);
		WriteU64(bytes, 120, blockBytes);
		for (size_t i = 128; i < 128 + blockBytes; ++i) bytes[i] = 0xB0;
		for (size_t i = 128 + blockBytes; i < bytes.size(); ++i) bytes[i] = 0xA0;
		return bytes;
	}

	void TestKtx2Ranges()
	{
		std::vector<unsigned char> bytes = MakeKtx2();
		Ktx2StreamInfo info = InspectKtx2Stream(bytes.data(), 128, bytes.size(), 2);
		CHECK(info.Valid());
		CHECK(info.format == TextureFormat::BC7_UNORM);
		CHECK(info.width == 4 && info.height == 2);
		CHECK(info.baseLevel == 1);
		CHECK(info.levels.size() == 2);
		CHECK(info.levels[0].sourceOffset == 144);
		CHECK(info.levels[1].sourceOffset == 128);
		CHECK(info.prefixResidentBytes[0] == 32);
		CHECK(info.prefixResidentBytes[1] == 16);
		Ktx2StreamInfo small = InspectKtx2Stream(bytes.data(), 128, bytes.size(), 4);
		CHECK(small.baseLevel == 0);

		TexturePayload payload = DecodeTexturePayload(bytes, false, true);
		CHECK(payload.Valid());
		CHECK(payload.cooked);
		CHECK(payload.levels.size() == 2);
		CHECK(payload.levels[0].bytes.size() == 16);
		CHECK(payload.levels[0].bytes[0] == 0xA0);
		CHECK(payload.levels[1].bytes[0] == 0xB0);
		TexturePayload equivalent = DecodeTexturePayload(bytes, false, true);
		CHECK(equivalent.levels[0].bytes == payload.levels[0].bytes);
		CHECK(equivalent.levels[1].bytes == payload.levels[1].bytes);

		WriteU64(bytes, 88, 15);
		CHECK(!InspectKtx2Stream(bytes.data(), 128, bytes.size(), 2).Valid());
		WriteU64(bytes, 88, 16);
		WriteU32(bytes, 44, 1);
		CHECK(!InspectKtx2Stream(bytes.data(), 128, bytes.size(), 2).Valid());
	}

	void TestCompressedFormats()
	{
		struct FormatCase
		{
			uint32_t vkFormat;
			TextureFormat format;
			uint64_t blockBytes;
		};
		const FormatCase cases[] = {
			{ 131, TextureFormat::BC1_UNORM, 8 },
			{ 132, TextureFormat::BC1_SRGB, 8 },
			{ 137, TextureFormat::BC3_UNORM, 16 },
			{ 138, TextureFormat::BC3_SRGB, 16 },
			{ 141, TextureFormat::BC5_UNORM, 16 },
			{ 143, TextureFormat::BC6H_UF, 16 },
			{ 145, TextureFormat::BC7_UNORM, 16 },
			{ 146, TextureFormat::BC7_SRGB, 16 }
		};
		for (const FormatCase& test : cases)
		{
			std::vector<unsigned char> bytes = MakeKtx2(test.vkFormat);
			Ktx2StreamInfo info = InspectKtx2Stream(bytes.data(), 128, bytes.size(), 2);
			CHECK(info.Valid());
			CHECK(info.format == test.format);
			CHECK(info.levels.size() == 2);
			CHECK(info.levels[0].sourceSize == test.blockBytes);
			CHECK(info.levels[1].sourceSize == test.blockBytes);
			TexturePayload payload = DecodeTexturePayload(bytes, false, true);
			CHECK(payload.Valid());
			CHECK(payload.format == test.format);
			CHECK(payload.levels.size() == 2);
			CHECK(payload.levels[0].bytes.size() == test.blockBytes);
			CHECK(payload.levels[1].bytes.size() == test.blockBytes);
		}
	}

	void TestOrdinaryImageMips()
	{
		std::vector<unsigned char> tga = MakeTga();
		TexturePayload payload = DecodeTexturePayload(tga, false, true);
		CHECK(payload.Valid());
		CHECK(!payload.cooked);
		CHECK(payload.format == TextureFormat::RGB8);
		CHECK(payload.channels == 3);
		CHECK(payload.levels.size() == 3);
		CHECK(payload.levels[0].bytes.size() == 4 * 4 * 3);
		CHECK(payload.levels[1].width == 2 && payload.levels[1].height == 2);
		const unsigned char expected[] = { 40, 80, 120, 160 };
		for (size_t pixel = 0; pixel < 4; ++pixel)
			for (size_t channel = 0; channel < 3; ++channel)
				CHECK(payload.levels[1].bytes[pixel * 3 + channel] == expected[pixel]);
		CHECK(payload.levels[2].bytes.size() == 3);
		CHECK(payload.levels[2].bytes[0] == 100);
		CHECK(payload.levels[2].bytes[1] == 100);
		CHECK(payload.levels[2].bytes[2] == 100);
		TexturePayload single = DecodeTexturePayload(tga, false, false);
		CHECK(single.levels.size() == 1);
		CHECK(single.levels[0].bytes == payload.levels[0].bytes);
	}
}

int main()
{
	TestKtx2Ranges();
	TestCompressedFormats();
	TestOrdinaryImageMips();
	if (failures != 0)
	{
		std::cerr << failures << " texture payload checks failed" << std::endl;
		return 1;
	}
	std::cout << "Texture payload tests passed" << std::endl;
	return 0;
}
