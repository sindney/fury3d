#include "MeshStreamPayload.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>

#include "LZ4/lz4.h"
#include "SHA1/sha1.h"

namespace
{
	constexpr uint32_t kLodRecordSize = 116;
	constexpr uint32_t kSubmeshRecordSize = 16;

	void AppendBytes(std::vector<unsigned char>& out, const void* data, size_t size)
	{
		const unsigned char* bytes = static_cast<const unsigned char*>(data);
		out.insert(out.end(), bytes, bytes + size);
	}

	void AppendU16(std::vector<unsigned char>& out, uint16_t value)
	{
		for (size_t i = 0; i < 2; ++i) out.push_back((unsigned char)(value >> (i * 8)));
	}

	void AppendU32(std::vector<unsigned char>& out, uint32_t value)
	{
		for (size_t i = 0; i < 4; ++i) out.push_back((unsigned char)(value >> (i * 8)));
	}

	void AppendU64(std::vector<unsigned char>& out, uint64_t value)
	{
		for (size_t i = 0; i < 8; ++i) out.push_back((unsigned char)(value >> (i * 8)));
	}

	void AppendFloat(std::vector<unsigned char>& out, float value)
	{
		uint32_t bits;
		std::memcpy(&bits, &value, sizeof(bits));
		AppendU32(out, bits);
	}

	bool ReadU16(const unsigned char*& cursor, const unsigned char* end, uint16_t& value)
	{
		if ((size_t)(end - cursor) < 2) return false;
		value = 0;
		for (size_t i = 0; i < 2; ++i) value |= (uint16_t)cursor[i] << (i * 8);
		cursor += 2;
		return true;
	}

	bool ReadU32(const unsigned char*& cursor, const unsigned char* end, uint32_t& value)
	{
		if ((size_t)(end - cursor) < 4) return false;
		value = 0;
		for (size_t i = 0; i < 4; ++i) value |= (uint32_t)cursor[i] << (i * 8);
		cursor += 4;
		return true;
	}

	bool ReadU64(const unsigned char*& cursor, const unsigned char* end, uint64_t& value)
	{
		if ((size_t)(end - cursor) < 8) return false;
		value = 0;
		for (size_t i = 0; i < 8; ++i) value |= (uint64_t)cursor[i] << (i * 8);
		cursor += 8;
		return true;
	}

	bool ReadFloat(const unsigned char*& cursor, const unsigned char* end, float& value)
	{
		uint32_t bits;
		if (!ReadU32(cursor, end, bits)) return false;
		std::memcpy(&value, &bits, sizeof(value));
		return true;
	}

	void Sha1(const void* data, size_t size, unsigned char out[20])
	{
		fury_sha1_ctx context;
		fury_sha1_init(&context);
		if (size > 0) fury_sha1_update(&context, data, size);
		fury_sha1_final(&context, out);
	}

	uint64_t AlignUp(uint64_t value)
	{
		return (value + fury::MeshStreamChunkAlignment - 1) & ~(uint64_t)(fury::MeshStreamChunkAlignment - 1);
	}

	uint32_t LayoutOf(const fury::MeshStreamLodData& lod)
	{
		uint32_t layout = 0;
		if (!lod.normals.empty()) layout |= fury::MeshStreamLayoutNormals;
		if (!lod.tangents.empty()) layout |= fury::MeshStreamLayoutTangents;
		if (!lod.uvs.empty()) layout |= fury::MeshStreamLayoutUVs;
		if (!lod.colors.empty()) layout |= fury::MeshStreamLayoutColors;
		return layout;
	}

	bool ValidateLod(const fury::MeshStreamLodData& lod, std::string& error)
	{
		if (lod.positions.empty() || lod.positions.size() % 3 != 0)
		{
			error = "MSTR positions must contain xyz triples";
			return false;
		}
		uint32_t vertices = (uint32_t)(lod.positions.size() / 3);
		if ((!lod.normals.empty() && lod.normals.size() != lod.positions.size()) ||
			(!lod.tangents.empty() && lod.tangents.size() != (size_t)vertices * 3) ||
			(!lod.uvs.empty() && lod.uvs.size() != (size_t)vertices * 2) ||
			(!lod.colors.empty() && lod.colors.size() != (size_t)vertices * 4))
		{
			error = "MSTR vertex channel size mismatch";
			return false;
		}
		for (const auto& submesh : lod.submeshes)
		{
			if (submesh.firstIndex > lod.indices.size() || submesh.indexCount > lod.indices.size() - submesh.firstIndex)
			{
				error = "MSTR submesh range is outside the index buffer";
				return false;
			}
		}
		if (!std::isfinite(lod.threshold) || lod.threshold < 0.0f || lod.threshold > 1.0f)
		{
			error = "MSTR LOD threshold is outside 0..1";
			return false;
		}
		return true;
	}

	void AppendFloats(std::vector<unsigned char>& out, const std::vector<float>& values)
	{
		for (float value : values) AppendFloat(out, value);
	}

	std::vector<unsigned char> RawChunk(const fury::MeshStreamLodData& lod)
	{
		std::vector<unsigned char> raw;
		AppendFloats(raw, lod.positions);
		AppendFloats(raw, lod.normals);
		AppendFloats(raw, lod.tangents);
		AppendFloats(raw, lod.uvs);
		AppendFloats(raw, lod.colors);
		for (uint32_t index : lod.indices) AppendU32(raw, index);
		return raw;
	}

	uint64_t ExpectedRawSize(uint32_t vertices, uint32_t indices, uint32_t layout)
	{
		uint64_t floats = (uint64_t)vertices * 3;
		if (layout & fury::MeshStreamLayoutNormals) floats += (uint64_t)vertices * 3;
		if (layout & fury::MeshStreamLayoutTangents) floats += (uint64_t)vertices * 3;
		if (layout & fury::MeshStreamLayoutUVs) floats += (uint64_t)vertices * 2;
		if (layout & fury::MeshStreamLayoutColors) floats += (uint64_t)vertices * 4;
		return floats * 4 + (uint64_t)indices * 4;
	}

	bool ReadFloats(const unsigned char*& cursor, const unsigned char* end, size_t count, std::vector<float>& out)
	{
		if ((size_t)(end - cursor) < count * 4) return false;
		out.resize(count);
		for (size_t i = 0; i < count; ++i) ReadFloat(cursor, end, out[i]);
		return true;
	}
}

namespace fury
{
	std::string ComputeMeshStreamContentKey(const std::vector<MeshStreamLodData>& lods)
	{
		std::vector<unsigned char> canonical;
		AppendU32(canonical, MeshStreamSchemaVersion);
		for (const MeshStreamLodData& lod : lods)
		{
			std::vector<unsigned char> raw = RawChunk(lod);
			AppendBytes(canonical, raw.data(), raw.size());
			AppendU32(canonical, LayoutOf(lod));
			AppendFloat(canonical, lod.threshold);
			AppendU32(canonical, lod.billboard ? 1 : 0);
			for (float value : lod.bounds) AppendFloat(canonical, value);
			AppendU32(canonical, (uint32_t)lod.submeshes.size());
			for (const auto& submesh : lod.submeshes)
			{
				AppendU32(canonical, submesh.firstIndex);
				AppendU32(canonical, submesh.indexCount);
				AppendU32(canonical, submesh.materialIndex);
			}
		}
		unsigned char hash[20];
		Sha1(canonical.data(), canonical.size(), hash);
		std::ostringstream out;
		out << std::hex << std::setfill('0');
		for (size_t i = 0; i < 8; ++i) out << std::setw(2) << (unsigned int)hash[i];
		return out.str();
	}

	std::string MeshStreamArtifactKey(const std::string& contentKey)
	{
		return "stream_meshes/MSTR_" + contentKey + ".mstr";
	}

	MeshStreamBuildResult BuildMeshStreamPayload(const std::vector<MeshStreamLodData>& lods, bool compress)
	{
		MeshStreamBuildResult result;
		if (lods.empty())
		{
			result.error = "MSTR requires at least one LOD";
			return result;
		}
		result.descriptor.contentKey = ComputeMeshStreamContentKey(lods);
		std::vector<std::vector<unsigned char>> chunks(lods.size());
		uint64_t descriptorSize = 0;
		for (size_t i = 0; i < lods.size(); ++i)
		{
			if (!ValidateLod(lods[i], result.error)) return result;
			descriptorSize += kLodRecordSize + lods[i].submeshes.size() * kSubmeshRecordSize;
		}
		uint64_t nextOffset = AlignUp(MeshStreamHeaderSize + descriptorSize);
		for (size_t i = 0; i < lods.size(); ++i)
		{
			const MeshStreamLodData& lod = lods[i];
			std::vector<unsigned char> raw = RawChunk(lod);
			MeshStreamLodDescriptor descriptor;
			descriptor.rawSize = raw.size();
			descriptor.residentBytes = raw.size() * 2;
			descriptor.vertexCount = (uint32_t)(lod.positions.size() / 3);
			descriptor.indexCount = (uint32_t)lod.indices.size();
			descriptor.vertexLayout = LayoutOf(lod);
			descriptor.submeshes = lod.submeshes;
			descriptor.bounds = lod.bounds;
			descriptor.threshold = lod.threshold;
			descriptor.billboard = lod.billboard;
			Sha1(raw.data(), raw.size(), descriptor.sha1.data());
			chunks[i] = std::move(raw);
			if (compress && !chunks[i].empty())
			{
				int bound = LZ4_compressBound((int)chunks[i].size());
				std::vector<unsigned char> compressed(bound);
				int size = LZ4_compress_default((const char*)chunks[i].data(), (char*)compressed.data(),
					(int)chunks[i].size(), bound);
				if (size <= 0)
				{
					result.error = "MSTR LZ4 compression failed";
					return result;
				}
				if ((size_t)size < chunks[i].size())
				{
					compressed.resize(size);
					chunks[i] = std::move(compressed);
					descriptor.codec = 1;
				}
			}
			descriptor.chunkOffset = nextOffset;
			descriptor.storedSize = chunks[i].size();
			nextOffset = AlignUp(nextOffset + chunks[i].size());
			result.descriptor.lods.push_back(descriptor);
		}

		result.bytes.resize(nextOffset, 0);
		const unsigned char magic[5] = { 'M', 'S', 'T', 'R', '_' };
		std::memcpy(result.bytes.data(), magic, 5);
		result.bytes[5] = 0;
		size_t headerCursor = 6;
		auto writeHeaderU16 = [&](uint16_t value) { for (size_t i = 0; i < 2; ++i) result.bytes[headerCursor++] = (unsigned char)(value >> (i * 8)); };
		auto writeHeaderU32 = [&](uint32_t value) { for (size_t i = 0; i < 4; ++i) result.bytes[headerCursor++] = (unsigned char)(value >> (i * 8)); };
		auto writeHeaderU64 = [&](uint64_t value) { for (size_t i = 0; i < 8; ++i) result.bytes[headerCursor++] = (unsigned char)(value >> (i * 8)); };
		writeHeaderU16((uint16_t)MeshStreamSchemaVersion);
		writeHeaderU32(MeshStreamHeaderSize);
		writeHeaderU32((uint32_t)lods.size());
		writeHeaderU64(descriptorSize);
		std::memcpy(result.bytes.data() + 24, result.descriptor.contentKey.data(), 16);
		headerCursor = 40;
		writeHeaderU64(nextOffset - AlignUp(MeshStreamHeaderSize + descriptorSize));
		writeHeaderU64(0);
		unsigned char headerHash[20];
		Sha1(result.bytes.data(), 56, headerHash);
		std::memcpy(result.bytes.data() + 56, headerHash, 20);

		std::vector<unsigned char> descriptorBytes;
		for (const MeshStreamLodDescriptor& descriptor : result.descriptor.lods)
		{
			AppendU64(descriptorBytes, descriptor.chunkOffset);
			AppendU64(descriptorBytes, descriptor.storedSize);
			AppendU64(descriptorBytes, descriptor.rawSize);
			AppendU64(descriptorBytes, descriptor.residentBytes);
			AppendU32(descriptorBytes, descriptor.vertexCount);
			AppendU32(descriptorBytes, descriptor.indexCount);
			AppendU32(descriptorBytes, (uint32_t)descriptor.submeshes.size());
			AppendU32(descriptorBytes, descriptor.vertexLayout);
			AppendFloat(descriptorBytes, descriptor.threshold);
			AppendU32(descriptorBytes, descriptor.billboard ? 1 : 0);
			for (float value : descriptor.bounds) AppendFloat(descriptorBytes, value);
			AppendBytes(descriptorBytes, descriptor.sha1.data(), descriptor.sha1.size());
			AppendU32(descriptorBytes, descriptor.codec);
			AppendU32(descriptorBytes, 4);
			AppendU64(descriptorBytes, 0);
			for (const auto& submesh : descriptor.submeshes)
			{
				AppendU32(descriptorBytes, submesh.firstIndex);
				AppendU32(descriptorBytes, submesh.indexCount);
				AppendU32(descriptorBytes, submesh.materialIndex);
				AppendU32(descriptorBytes, 0);
			}
		}
		std::memcpy(result.bytes.data() + MeshStreamHeaderSize, descriptorBytes.data(), descriptorBytes.size());
		for (size_t i = 0; i < chunks.size(); ++i)
			std::memcpy(result.bytes.data() + result.descriptor.lods[i].chunkOffset, chunks[i].data(), chunks[i].size());
		return result;
	}

	uint64_t MeshStreamDescriptorByteSize(const unsigned char* bytes, size_t size)
	{
		if (!bytes || size < 24 || std::memcmp(bytes, "MSTR_", 5) != 0)
			return 0;
		uint64_t descriptorSize = 0;
		for (size_t i = 0; i < 8; ++i)
			descriptorSize |= (uint64_t)bytes[16 + i] << (i * 8);
		return MeshStreamHeaderSize + descriptorSize;
	}

	MeshStreamDescriptor ReadMeshStreamDescriptor(const unsigned char* bytes, size_t size,
		uint64_t fileSize, std::string& error)
	{
		MeshStreamDescriptor out;
		error.clear();
		if (!bytes || size < MeshStreamHeaderSize || std::memcmp(bytes, "MSTR_", 5) != 0)
		{
			error = "invalid MSTR header";
			return out;
		}
		const unsigned char* cursor = bytes + 5;
		const unsigned char* end = bytes + size;
		uint8_t flags = *cursor++;
		uint16_t version;
		uint32_t headerSize, lodCount;
		uint64_t descriptorSize, payloadBytes, reserved;
		if (!ReadU16(cursor, end, version) || !ReadU32(cursor, end, headerSize) ||
			!ReadU32(cursor, end, lodCount) || !ReadU64(cursor, end, descriptorSize))
		{
			error = "truncated MSTR header";
			return out;
		}
		if (flags != 0 || version != MeshStreamSchemaVersion || headerSize != MeshStreamHeaderSize || lodCount == 0 ||
			(size_t)headerSize + descriptorSize > size)
		{
			error = "unsupported or truncated MSTR descriptor";
			return out;
		}
		char key[17] = {};
		std::memcpy(key, cursor, 16);
		cursor += 16;
		out.contentKey = key;
		if (!ReadU64(cursor, end, payloadBytes) || !ReadU64(cursor, end, reserved) || cursor != bytes + 56)
		{
			error = "truncated MSTR payload metadata";
			out.lods.clear();
			return out;
		}
		unsigned char headerHash[20];
		Sha1(bytes, 56, headerHash);
		if (std::memcmp(headerHash, cursor, 20) != 0)
		{
			error = "MSTR header SHA-1 mismatch";
			out.lods.clear();
			return out;
		}
		cursor += 24;
		const unsigned char* descriptorEnd = bytes + headerSize + descriptorSize;
		uint64_t previousEnd = AlignUp(headerSize + descriptorSize);
		for (uint32_t i = 0; i < lodCount; ++i)
		{
			MeshStreamLodDescriptor descriptor;
			uint32_t submeshCount, billboard, indexWidth;
			uint64_t recordReserved;
			if (!ReadU64(cursor, descriptorEnd, descriptor.chunkOffset) ||
				!ReadU64(cursor, descriptorEnd, descriptor.storedSize) ||
				!ReadU64(cursor, descriptorEnd, descriptor.rawSize) ||
				!ReadU64(cursor, descriptorEnd, descriptor.residentBytes) ||
				!ReadU32(cursor, descriptorEnd, descriptor.vertexCount) ||
				!ReadU32(cursor, descriptorEnd, descriptor.indexCount) ||
				!ReadU32(cursor, descriptorEnd, submeshCount) ||
				!ReadU32(cursor, descriptorEnd, descriptor.vertexLayout) ||
				!ReadFloat(cursor, descriptorEnd, descriptor.threshold) ||
				!ReadU32(cursor, descriptorEnd, billboard))
			{
				error = "truncated MSTR LOD record";
				out.lods.clear();
				return out;
			}
			for (float& value : descriptor.bounds) ReadFloat(cursor, descriptorEnd, value);
			std::memcpy(descriptor.sha1.data(), cursor, 20);
			cursor += 20;
			if (!ReadU32(cursor, descriptorEnd, descriptor.codec) || !ReadU32(cursor, descriptorEnd, indexWidth) ||
				!ReadU64(cursor, descriptorEnd, recordReserved))
			{
				error = "truncated MSTR chunk metadata";
				out.lods.clear();
				return out;
			}
			descriptor.billboard = billboard != 0;
			for (uint32_t s = 0; s < submeshCount; ++s)
			{
				MeshStreamSubmesh submesh;
				uint32_t submeshReserved;
				if (!ReadU32(cursor, descriptorEnd, submesh.firstIndex) ||
					!ReadU32(cursor, descriptorEnd, submesh.indexCount) ||
					!ReadU32(cursor, descriptorEnd, submesh.materialIndex) ||
					!ReadU32(cursor, descriptorEnd, submeshReserved))
				{
					error = "truncated MSTR submesh record";
					out.lods.clear();
					return out;
				}
				descriptor.submeshes.push_back(submesh);
			}
			if (descriptor.chunkOffset != AlignUp(descriptor.chunkOffset) || descriptor.chunkOffset < previousEnd ||
				descriptor.chunkOffset > fileSize || descriptor.storedSize > fileSize - descriptor.chunkOffset ||
				descriptor.rawSize != ExpectedRawSize(descriptor.vertexCount, descriptor.indexCount, descriptor.vertexLayout) ||
				descriptor.codec > 1 || indexWidth != 4)
			{
				error = "invalid MSTR LOD chunk range or layout";
				out.lods.clear();
				return out;
			}
			for (const auto& submesh : descriptor.submeshes)
			{
				if (submesh.firstIndex > descriptor.indexCount || submesh.indexCount > descriptor.indexCount - submesh.firstIndex)
				{
					error = "invalid MSTR submesh range";
					out.lods.clear();
					return out;
				}
			}
			previousEnd = AlignUp(descriptor.chunkOffset + descriptor.storedSize);
			out.lods.push_back(std::move(descriptor));
		}
		if (cursor != descriptorEnd)
		{
			error = "MSTR descriptor size mismatch";
			out.lods.clear();
		}
		return out;
	}

	MeshStreamReadResult ReadMeshStreamLod(const MeshStreamDescriptor& descriptor, uint32_t lod,
		const unsigned char* bytes, size_t size)
	{
		MeshStreamReadResult out;
		if (lod >= descriptor.lods.size() || (!bytes && size > 0))
		{
			out.error = "MSTR LOD index is out of range";
			return out;
		}
		const MeshStreamLodDescriptor& source = descriptor.lods[lod];
		if (size != source.storedSize || source.rawSize > std::numeric_limits<size_t>::max())
		{
			out.error = "MSTR LOD stored size mismatch";
			return out;
		}
		std::vector<unsigned char> raw;
		if (source.codec == 0)
		{
			if (source.rawSize != source.storedSize)
			{
				out.error = "MSTR raw LOD size mismatch";
				return out;
			}
			raw.assign(bytes, bytes + size);
		}
		else if (source.codec == 1)
		{
			raw.resize((size_t)source.rawSize);
			int got = LZ4_decompress_safe((const char*)bytes, (char*)raw.data(), (int)size, (int)raw.size());
			if (got != (int)raw.size())
			{
				out.error = "MSTR LOD LZ4 decode failed";
				return out;
			}
		}
		else
		{
			out.error = "unsupported MSTR LOD codec";
			return out;
		}
		unsigned char hash[20];
		Sha1(raw.data(), raw.size(), hash);
		if (std::memcmp(hash, source.sha1.data(), 20) != 0)
		{
			out.error = "MSTR LOD SHA-1 mismatch";
			return out;
		}
		const unsigned char* cursor = raw.data();
		const unsigned char* end = raw.data() + raw.size();
		size_t vertices = source.vertexCount;
		if (!ReadFloats(cursor, end, vertices * 3, out.data.positions)) out.error = "truncated MSTR positions";
		if ((source.vertexLayout & MeshStreamLayoutNormals) && !ReadFloats(cursor, end, vertices * 3, out.data.normals)) out.error = "truncated MSTR normals";
		if ((source.vertexLayout & MeshStreamLayoutTangents) && !ReadFloats(cursor, end, vertices * 3, out.data.tangents)) out.error = "truncated MSTR tangents";
		if ((source.vertexLayout & MeshStreamLayoutUVs) && !ReadFloats(cursor, end, vertices * 2, out.data.uvs)) out.error = "truncated MSTR UVs";
		if ((source.vertexLayout & MeshStreamLayoutColors) && !ReadFloats(cursor, end, vertices * 4, out.data.colors)) out.error = "truncated MSTR colors";
		if (!out.error.empty()) return out;
		out.data.indices.resize(source.indexCount);
		for (uint32_t& index : out.data.indices)
			if (!ReadU32(cursor, end, index))
			{
				out.error = "truncated MSTR indices";
				return out;
			}
		if (cursor != end)
		{
			out.error = "MSTR LOD trailing payload bytes";
			return out;
		}
		out.data.submeshes = source.submeshes;
		out.data.bounds = source.bounds;
		out.data.threshold = source.threshold;
		out.data.billboard = source.billboard;
		return out;
	}
}
