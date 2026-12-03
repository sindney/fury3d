#ifndef _FURY_RHI_VISIBILITY_H_
#define _FURY_RHI_VISIBILITY_H_

#include <cstdint>
#include <cstring>

namespace fury
{
	// High word = sortable depth bits; low word = 25-bit record + 7-bit triangle.
	inline constexpr std::uint64_t RHI_VISIBILITY_EMPTY = ~std::uint64_t(0);

	// Compatibility path clear values for the separate depth and identity buffers.
	inline constexpr std::uint32_t RHI_VISIBILITY_DEPTH_CLEAR = 0xffffffffu;
	inline constexpr std::uint32_t RHI_VISIBILITY_IDENTITY_CLEAR = 0xffffffffu;

	inline constexpr std::uint32_t RHI_VISIBILITY_MAX_VISIBLE_RECORDS = 1u << 25;
	inline constexpr std::uint32_t RHI_VISIBILITY_MAX_CLUSTER_TRIANGLES = 128;
	inline constexpr std::uint32_t RHI_VISIBILITY_WORD_BYTES = 8;
	inline constexpr std::uint32_t RHI_VISIBILITY_COMPAT_WORD_BYTES = 4;

	// Positive float bit patterns preserve numeric order in [0,1].
	inline std::uint32_t EncodeVisibilityDepthBits(float depth)
	{
		if (depth < 0.0f)
			depth = 0.0f;
		if (depth > 1.0f)
			depth = 1.0f;
		std::uint32_t bits;
		std::memcpy(&bits, &depth, sizeof(bits));
		return bits;
	}

	inline float DecodeVisibilityDepth(std::uint32_t bits)
	{
		float depth;
		std::memcpy(&depth, &bits, sizeof(depth));
		return depth;
	}

	inline constexpr bool IsValidVisibleRecordIndex(std::uint32_t record)
	{
		return record < RHI_VISIBILITY_MAX_VISIBLE_RECORDS;
	}

	inline constexpr bool IsValidClusterTriangleIndex(std::uint32_t triangle)
	{
		return triangle < RHI_VISIBILITY_MAX_CLUSTER_TRIANGLES;
	}

	// Low word: record index in bits 31..7, triangle index in bits 6..0.
	inline constexpr std::uint32_t EncodeVisibilityIdentity(std::uint32_t record, std::uint32_t triangle)
	{
		return (record << 7) | triangle;
	}

	inline constexpr std::uint64_t EncodeVisibilityWord(std::uint32_t depthBits, std::uint32_t identity)
	{
		return (std::uint64_t(depthBits) << 32) | identity;
	}

	inline std::uint64_t PackVisibility(float depth, std::uint32_t record, std::uint32_t triangle)
	{
		return EncodeVisibilityWord(EncodeVisibilityDepthBits(depth),
			EncodeVisibilityIdentity(record, triangle));
	}

	inline constexpr std::uint32_t DecodeVisibilityDepthBits(std::uint64_t word)
	{
		return std::uint32_t(word >> 32);
	}

	inline constexpr std::uint32_t DecodeVisibilityRecord(std::uint64_t word)
	{
		return std::uint32_t((word >> 7) & 0x01ffffffu);
	}

	inline constexpr std::uint32_t DecodeVisibilityTriangle(std::uint64_t word)
	{
		return std::uint32_t(word & 0x7fu);
	}

	inline constexpr bool IsEmptyVisibilityWord(std::uint64_t word)
	{
		return word == RHI_VISIBILITY_EMPTY;
	}

	// Returns false on byte overflow.
	inline bool ComputeVisibilityBufferBytes(std::uint32_t width, std::uint32_t height, std::uint64_t& outBytes)
	{
		const std::uint64_t pixels = std::uint64_t(width) * std::uint64_t(height);
		if (pixels > (~std::uint64_t(0)) / RHI_VISIBILITY_WORD_BYTES)
			return false;
		outBytes = pixels * RHI_VISIBILITY_WORD_BYTES;
		return true;
	}

	// One 32-bit word per pixel in each compatibility buffer.
	inline bool ComputeVisibilityCompatBufferBytes(std::uint32_t width, std::uint32_t height, std::uint64_t& outBytes)
	{
		const std::uint64_t pixels = std::uint64_t(width) * std::uint64_t(height);
		if (pixels > (~std::uint64_t(0)) / RHI_VISIBILITY_COMPAT_WORD_BYTES)
			return false;
		outBytes = pixels * RHI_VISIBILITY_COMPAT_WORD_BYTES;
		return true;
	}
}

#endif
