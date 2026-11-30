#ifndef _FURY_MESH_STREAM_PAYLOAD_H_
#define _FURY_MESH_STREAM_PAYLOAD_H_

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "Macros.h"

namespace fury
{
	constexpr uint32_t MeshStreamSchemaVersion = 1;
	constexpr uint32_t MeshStreamHeaderSize = 80;
	constexpr uint32_t MeshStreamChunkAlignment = 64;
	constexpr uint32_t MeshStreamLayoutNormals = 1u << 0;
	constexpr uint32_t MeshStreamLayoutTangents = 1u << 1;
	constexpr uint32_t MeshStreamLayoutUVs = 1u << 2;
	constexpr uint32_t MeshStreamLayoutColors = 1u << 3;

	struct MeshStreamSubmesh
	{
		uint32_t firstIndex = 0;
		uint32_t indexCount = 0;
		uint32_t materialIndex = 0;
	};

	struct MeshStreamLodData
	{
		std::vector<float> positions;
		std::vector<float> normals;
		std::vector<float> tangents;
		std::vector<float> uvs;
		std::vector<float> colors;
		std::vector<uint32_t> indices;
		std::vector<MeshStreamSubmesh> submeshes;
		std::array<float, 6> bounds = {};
		float threshold = 1.0f;
		bool billboard = false;
	};

	struct MeshStreamLodDescriptor
	{
		uint64_t chunkOffset = 0;
		uint64_t storedSize = 0;
		uint64_t rawSize = 0;
		uint64_t residentBytes = 0;
		uint32_t vertexCount = 0;
		uint32_t indexCount = 0;
		uint32_t vertexLayout = 0;
		uint32_t codec = 0;
		std::array<unsigned char, 20> sha1 = {};
		std::vector<MeshStreamSubmesh> submeshes;
		std::array<float, 6> bounds = {};
		float threshold = 1.0f;
		bool billboard = false;
	};

	struct MeshStreamDescriptor
	{
		std::string contentKey;
		std::vector<MeshStreamLodDescriptor> lods;
	};

	struct MeshStreamBuildResult
	{
		MeshStreamDescriptor descriptor;
		std::vector<unsigned char> bytes;
		std::string error;
		bool Valid() const { return !descriptor.lods.empty() && !bytes.empty() && error.empty(); }
	};

	struct MeshStreamReadResult
	{
		MeshStreamLodData data;
		std::string error;
		bool Valid() const { return !data.positions.empty() && error.empty(); }
	};

	FURY_API MeshStreamBuildResult BuildMeshStreamPayload(const std::vector<MeshStreamLodData>& lods, bool compress = true);
	FURY_API uint64_t MeshStreamDescriptorByteSize(const unsigned char* bytes, size_t size);
	FURY_API MeshStreamDescriptor ReadMeshStreamDescriptor(const unsigned char* bytes, size_t size,
		uint64_t fileSize, std::string& error);
	FURY_API MeshStreamReadResult ReadMeshStreamLod(const MeshStreamDescriptor& descriptor, uint32_t lod,
		const unsigned char* bytes, size_t size);
	FURY_API std::string ComputeMeshStreamContentKey(const std::vector<MeshStreamLodData>& lods);
	FURY_API std::string MeshStreamArtifactKey(const std::string& contentKey);
}

#endif // _FURY_MESH_STREAM_PAYLOAD_H_
