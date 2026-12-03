#include "Fury/RHI/RHIVisibility.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <type_traits>

namespace
{
	using namespace fury;

	static_assert(RHI_VISIBILITY_EMPTY == ~std::uint64_t(0));
	static_assert(RHI_VISIBILITY_DEPTH_CLEAR == 0xffffffffu);
	static_assert(RHI_VISIBILITY_IDENTITY_CLEAR == 0xffffffffu);
	static_assert(RHI_VISIBILITY_MAX_VISIBLE_RECORDS == (1u << 25));
	static_assert(RHI_VISIBILITY_MAX_CLUSTER_TRIANGLES == 128);
	static_assert(RHI_VISIBILITY_WORD_BYTES == 8);
	static_assert(RHI_VISIBILITY_COMPAT_WORD_BYTES == 4);
	static_assert((RHI_VISIBILITY_MAX_VISIBLE_RECORDS - 1) < (1u << 25));
	static_assert(((RHI_VISIBILITY_MAX_VISIBLE_RECORDS - 1) << 7) < 0xffffffffu);
	static_assert(EncodeVisibilityIdentity(RHI_VISIBILITY_MAX_VISIBLE_RECORDS - 1,
		RHI_VISIBILITY_MAX_CLUSTER_TRIANGLES - 1) == 0xffffffffu);
	static_assert(DecodeVisibilityRecord(RHI_VISIBILITY_EMPTY) == 0x01ffffffu);
	static_assert(DecodeVisibilityTriangle(RHI_VISIBILITY_EMPTY) == 0x7fu);
	static_assert(DecodeVisibilityDepthBits(RHI_VISIBILITY_EMPTY) == 0xffffffffu);
	static_assert(IsEmptyVisibilityWord(RHI_VISIBILITY_EMPTY));
	static_assert(!IsEmptyVisibilityWord(0));

	int failures = 0;

	void Check(bool condition, const char *expression)
	{
		if (condition)
			return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)
}

int main()
{
	CHECK(EncodeVisibilityDepthBits(0.0f) == 0x00000000u);
	CHECK(EncodeVisibilityDepthBits(1.0f) == 0x3f800000u);
	CHECK(EncodeVisibilityDepthBits(0.5f) == 0x3f000000u);
	CHECK(DecodeVisibilityDepth(0x3f000000u) == 0.5f);
	CHECK(DecodeVisibilityDepth(EncodeVisibilityDepthBits(1.0f / 3.0f)) == 1.0f / 3.0f);

	// Clamping to the [0,1] depth contract.
	CHECK(EncodeVisibilityDepthBits(-0.5f) == EncodeVisibilityDepthBits(0.0f));
	CHECK(EncodeVisibilityDepthBits(1.5f) == EncodeVisibilityDepthBits(1.0f));
	CHECK(DecodeVisibilityDepth(EncodeVisibilityDepthBits(2.0f)) == 1.0f);

	// Sortable: float order in [0,1] matches integer order of the encoded bits.
	CHECK(EncodeVisibilityDepthBits(0.25f) < EncodeVisibilityDepthBits(0.5f));
	CHECK(EncodeVisibilityDepthBits(0.5f) < EncodeVisibilityDepthBits(0.75f));
	const float next = std::nextafter(0.5f, 1.0f);
	CHECK(EncodeVisibilityDepthBits(0.5f) < EncodeVisibilityDepthBits(next));
	CHECK(DecodeVisibilityDepth(EncodeVisibilityDepthBits(next)) == next);

	// Budget validation.
	CHECK(IsValidVisibleRecordIndex(0));
	CHECK(IsValidVisibleRecordIndex(RHI_VISIBILITY_MAX_VISIBLE_RECORDS - 1));
	CHECK(!IsValidVisibleRecordIndex(RHI_VISIBILITY_MAX_VISIBLE_RECORDS));
	CHECK(!IsValidVisibleRecordIndex(0xffffffffu));
	CHECK(IsValidClusterTriangleIndex(0));
	CHECK(IsValidClusterTriangleIndex(RHI_VISIBILITY_MAX_CLUSTER_TRIANGLES - 1));
	CHECK(!IsValidClusterTriangleIndex(RHI_VISIBILITY_MAX_CLUSTER_TRIANGLES));
	CHECK(!IsValidClusterTriangleIndex(0xffffffffu));

	// Round trips, including the maximum encodable record and triangle.
	CHECK(EncodeVisibilityIdentity(0, 0) == 0u);
	CHECK(EncodeVisibilityIdentity(1, 0) == 128u);
	CHECK(EncodeVisibilityIdentity(0, 1) == 1u);
	CHECK(DecodeVisibilityRecord(EncodeVisibilityIdentity(12345, 67)) == 12345);
	CHECK(DecodeVisibilityTriangle(EncodeVisibilityIdentity(12345, 67)) == 67);
	const std::uint64_t maxWord = PackVisibility(0.5f,
		RHI_VISIBILITY_MAX_VISIBLE_RECORDS - 1, RHI_VISIBILITY_MAX_CLUSTER_TRIANGLES - 1);
	CHECK(DecodeVisibilityDepth(DecodeVisibilityDepthBits(maxWord)) == 0.5f);
	CHECK(DecodeVisibilityRecord(maxWord) == RHI_VISIBILITY_MAX_VISIBLE_RECORDS - 1);
	CHECK(DecodeVisibilityTriangle(maxWord) == RHI_VISIBILITY_MAX_CLUSTER_TRIANGLES - 1);
	CHECK(DecodeVisibilityDepthBits(maxWord) == 0x3f000000u);

	// Empty pixels.
	CHECK(IsEmptyVisibilityWord(RHI_VISIBILITY_EMPTY));
	CHECK(!IsEmptyVisibilityWord(PackVisibility(1.0f, 0, 0)));
	CHECK(!IsEmptyVisibilityWord(0));

	// Nearest surface wins under 64-bit atomic minimum.
	const std::uint64_t nearWord = PackVisibility(0.25f, 7, 3);
	const std::uint64_t farWord = PackVisibility(0.75f, 9, 1);
	CHECK(nearWord < farWord);
	CHECK(std::min(nearWord, farWord) == nearWord);
	CHECK(std::min(RHI_VISIBILITY_EMPTY, farWord) == farWord);

	// Equal depth: the lowest identity (record, then triangle) wins the tie.
	const std::uint32_t depthBits = EncodeVisibilityDepthBits(0.5f);
	const std::uint64_t tieLow = EncodeVisibilityWord(depthBits, EncodeVisibilityIdentity(4, 2));
	const std::uint64_t tieHighTri = EncodeVisibilityWord(depthBits, EncodeVisibilityIdentity(4, 9));
	const std::uint64_t tieHighRecord = EncodeVisibilityWord(depthBits, EncodeVisibilityIdentity(5, 0));
	CHECK(tieLow < tieHighTri);
	CHECK(tieLow < tieHighRecord);
	CHECK(tieHighTri < tieHighRecord);
	CHECK(DecodeVisibilityRecord(tieLow) == 4);
	CHECK(DecodeVisibilityTriangle(tieLow) == 2);

	// Compatibility path winners mirror the packed minimum.
	const std::uint32_t compatDepthNear = EncodeVisibilityDepthBits(0.1f);
	const std::uint32_t compatDepthFar = EncodeVisibilityDepthBits(0.9f);
	CHECK(compatDepthNear < compatDepthFar);
	CHECK(RHI_VISIBILITY_DEPTH_CLEAR > compatDepthFar);
	CHECK(RHI_VISIBILITY_IDENTITY_CLEAR == 0xffffffffu);

	// Pixel byte sizing.
	std::uint64_t bytes = 0;
	CHECK(ComputeVisibilityBufferBytes(1920, 1080, bytes));
	CHECK(bytes == std::uint64_t(1920) * 1080 * RHI_VISIBILITY_WORD_BYTES);
	CHECK(ComputeVisibilityCompatBufferBytes(1920, 1080, bytes));
	CHECK(bytes == std::uint64_t(1920) * 1080 * RHI_VISIBILITY_COMPAT_WORD_BYTES);
	CHECK(ComputeVisibilityBufferBytes(0, 0, bytes));
	CHECK(bytes == 0);
	CHECK(ComputeVisibilityCompatBufferBytes(0, 1080, bytes));
	CHECK(bytes == 0);

	// Overflow is rejected instead of wrapping.
	CHECK(!ComputeVisibilityBufferBytes(0x40000000u, 0xc0000000u, bytes));
	CHECK(ComputeVisibilityCompatBufferBytes(0x40000000u, 0xc0000000u, bytes));
	CHECK(bytes == std::uint64_t(0x40000000u) * 0xc0000000u * RHI_VISIBILITY_COMPAT_WORD_BYTES);
	CHECK(!ComputeVisibilityBufferBytes(0xffffffffu, 0xffffffffu, bytes));
	CHECK(!ComputeVisibilityCompatBufferBytes(0xffffffffu, 0xffffffffu, bytes));

	if (failures != 0)
		return 1;
	std::cout << "RHI visibility API tests passed" << std::endl;
	return 0;
}
