#include "Fury/MeshStreamPayload.h"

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

	MeshStreamLodData MakeLod(float scale, float threshold)
	{
		MeshStreamLodData lod;
		lod.positions = { 0, 0, 0, scale, 0, 0, 0, scale, 0, scale, scale, 0 };
		lod.normals = lod.positions;
		lod.tangents.resize(12, 0.25f);
		lod.uvs = { 0, 0, 1, 0, 0, 1, 1, 1 };
		lod.colors.resize(16, 0.5f);
		lod.indices = { 0, 1, 2, 1, 3, 2 };
		lod.submeshes = { { 0, 3, 0 }, { 3, 3, 2 } };
		lod.bounds = { 0, 0, 0, scale, scale, 0 };
		lod.threshold = threshold;
		return lod;
	}

	void TestRoundTrip()
	{
		std::vector<MeshStreamLodData> source = { MakeLod(2.0f, 1.0f), MakeLod(1.0f, 0.5f) };
		MeshStreamBuildResult built = BuildMeshStreamPayload(source, true);
		CHECK(built.Valid());
		CHECK(built.descriptor.contentKey.size() == 16);
		CHECK(built.descriptor.contentKey == ComputeMeshStreamContentKey(source));
		CHECK(MeshStreamArtifactKey(built.descriptor.contentKey).find("stream_meshes/MSTR_") == 0);
		CHECK(built.descriptor.lods.size() == 2);
		std::string error;
		MeshStreamDescriptor descriptor = ReadMeshStreamDescriptor(built.bytes.data(),
			(size_t)built.descriptor.lods[0].chunkOffset, built.bytes.size(), error);
		CHECK(descriptor.lods.size() == 2);
		CHECK(descriptor.contentKey == built.descriptor.contentKey);
		for (size_t i = 0; i < descriptor.lods.size(); ++i)
		{
			const auto& lod = descriptor.lods[i];
			CHECK(lod.chunkOffset % MeshStreamChunkAlignment == 0);
			CHECK(lod.residentBytes == lod.rawSize * 2);
			if (i > 0)
				CHECK(lod.chunkOffset >= descriptor.lods[i - 1].chunkOffset + descriptor.lods[i - 1].storedSize);
			MeshStreamReadResult loaded = ReadMeshStreamLod(descriptor, (uint32_t)i,
				built.bytes.data() + lod.chunkOffset, (size_t)lod.storedSize);
			CHECK(loaded.Valid());
			CHECK(loaded.data.positions == source[i].positions);
			CHECK(loaded.data.normals == source[i].normals);
			CHECK(loaded.data.tangents == source[i].tangents);
			CHECK(loaded.data.uvs == source[i].uvs);
			CHECK(loaded.data.colors == source[i].colors);
			CHECK(loaded.data.indices == source[i].indices);
			CHECK(loaded.data.submeshes.size() == 2);
			CHECK(loaded.data.submeshes[1].materialIndex == 2);
			CHECK(loaded.data.bounds == source[i].bounds);
			CHECK(loaded.data.threshold == source[i].threshold);
		}
	}

	void TestIndependentChunksAndCorruption()
	{
		std::vector<MeshStreamLodData> source = { MakeLod(2.0f, 1.0f), MakeLod(1.0f, 0.5f) };
		MeshStreamBuildResult built = BuildMeshStreamPayload(source, true);
		std::string error;
		MeshStreamDescriptor descriptor = ReadMeshStreamDescriptor(built.bytes.data(), built.bytes.size(), built.bytes.size(), error);
		size_t other = descriptor.lods[1].chunkOffset;
		built.bytes[other] ^= 0x5a;
		const auto& first = descriptor.lods[0];
		MeshStreamReadResult loaded = ReadMeshStreamLod(descriptor, 0,
			built.bytes.data() + first.chunkOffset, (size_t)first.storedSize);
		CHECK(loaded.Valid());
		const auto& second = descriptor.lods[1];
		CHECK(!ReadMeshStreamLod(descriptor, 1,
			built.bytes.data() + second.chunkOffset, (size_t)second.storedSize).Valid());
		CHECK(!ReadMeshStreamLod(descriptor, 1, built.bytes.data() + second.chunkOffset, 4).Valid());
	}

	void TestContentKeysAndRawChunks()
	{
		std::vector<MeshStreamLodData> source = { MakeLod(1.0f, 1.0f), MakeLod(0.5f, 0.5f) };
		std::string key = ComputeMeshStreamContentKey(source);
		source[0].positions[0] += 1.0f;
		CHECK(ComputeMeshStreamContentKey(source) != key);
		source = { MakeLod(1.0f, 1.0f), MakeLod(0.5f, 0.5f) };
		source[1].threshold = 0.25f;
		CHECK(ComputeMeshStreamContentKey(source) != key);
		source = { MakeLod(1.0f, 1.0f), MakeLod(0.5f, 0.5f) };
		MeshStreamBuildResult raw = BuildMeshStreamPayload(source, false);
		CHECK(raw.Valid());
		CHECK(raw.descriptor.lods[0].codec == 0);
		CHECK(raw.descriptor.lods[0].storedSize == raw.descriptor.lods[0].rawSize);
		std::string error;
		MeshStreamDescriptor descriptor = ReadMeshStreamDescriptor(raw.bytes.data(), raw.bytes.size(), raw.bytes.size(), error);
		CHECK(ReadMeshStreamLod(descriptor, 0,
			raw.bytes.data() + descriptor.lods[0].chunkOffset, (size_t)descriptor.lods[0].storedSize).Valid());
		raw.bytes[10] ^= 1;
		CHECK(ReadMeshStreamDescriptor(raw.bytes.data(), raw.bytes.size(), raw.bytes.size(), error).lods.empty());
	}
}

int main()
{
	TestRoundTrip();
	TestIndependentChunksAndCorruption();
	TestContentKeysAndRawChunks();
	if (failures != 0)
	{
		std::cerr << failures << " mesh stream payload checks failed" << std::endl;
		return 1;
	}
	std::cout << "Mesh stream payload tests passed" << std::endl;
	return 0;
}
