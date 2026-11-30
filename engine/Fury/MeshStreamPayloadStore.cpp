#include "MeshStreamPayloadStore.h"

#include <filesystem>
#include <fstream>

#include "Fury/AssetBackend.h"

namespace fury
{
	bool StoreMeshStreamPayload(DdcStore& ddc, const std::vector<MeshStreamLodData>& lods,
		MeshStreamDescriptor& descriptor, std::string& error)
	{
		MeshStreamBuildResult built = BuildMeshStreamPayload(lods, true);
		if (!built.Valid())
		{
			error = built.error;
			return false;
		}
		std::error_code ec;
		std::filesystem::create_directories(ddc.Root(), ec);
		if (ec)
		{
			error = "cannot create mesh stream DDC directory";
			return false;
		}
		std::string temporary = ddc.Root() + "/MSTR_" + built.descriptor.contentKey + ".tmp";
		{
			std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
			stream.write((const char*)built.bytes.data(), (std::streamsize)built.bytes.size());
			if (!stream)
			{
				error = "cannot write mesh stream temporary payload";
				return false;
			}
		}
		std::string stored = ddc.Store(built.descriptor.contentKey, temporary, ".mstr");
		std::filesystem::remove(temporary, ec);
		if (stored.empty())
		{
			error = "cannot store mesh stream payload " + built.descriptor.contentKey;
			return false;
		}
		descriptor = std::move(built.descriptor);
		return true;
	}

	MeshStreamDescriptor LoadMeshStreamDescriptor(const std::string& contentKey, DdcStore& ddc, std::string& error)
	{
		error.clear();
		std::string packedKey = MeshStreamArtifactKey(contentKey);
		uint64_t fileSize = 0;
		bool packed = AssetBackend::AssetSize(packedKey, fileSize, true);
		std::string path = packed ? packedKey : ddc.Lookup(contentKey, ".mstr");
		if (!packed)
		{
			if (path.empty())
			{
				error = "missing mesh stream payload " + contentKey;
				return {};
			}
			std::error_code ec;
			fileSize = std::filesystem::file_size(path, ec);
			if (ec)
			{
				error = "cannot stat mesh stream payload " + contentKey;
				return {};
			}
		}
		std::vector<unsigned char> header;
		std::string readError;
		bool ok = packed ? AssetBackend::ReadPackedRange(path, 0, MeshStreamHeaderSize, header, readError)
			: AssetBackend::ReadAssetRange(path, 0, MeshStreamHeaderSize, header, readError);
		if (!ok)
		{
			error = readError;
			return {};
		}
		uint64_t descriptorBytes = MeshStreamDescriptorByteSize(header.data(), header.size());
		if (descriptorBytes < MeshStreamHeaderSize || descriptorBytes > fileSize || descriptorBytes > 64ull * 1024 * 1024)
		{
			error = "invalid mesh stream descriptor size for " + contentKey;
			return {};
		}
		std::vector<unsigned char> bytes;
		ok = packed ? AssetBackend::ReadPackedRange(path, 0, (size_t)descriptorBytes, bytes, readError)
			: AssetBackend::ReadAssetRange(path, 0, (size_t)descriptorBytes, bytes, readError);
		if (!ok)
		{
			error = readError;
			return {};
		}
		MeshStreamDescriptor descriptor = ReadMeshStreamDescriptor(bytes.data(), bytes.size(), fileSize, error);
		if (!error.empty())
			return {};
		if (descriptor.contentKey != contentKey)
		{
			error = "mesh stream content key mismatch for " + contentKey;
			return {};
		}
		return descriptor;
	}

	MeshStreamReadResult LoadMeshStreamLod(const MeshStreamDescriptor& descriptor, uint32_t lod,
		DdcStore& ddc, std::string& error)
	{
		error.clear();
		if (lod >= descriptor.lods.size())
		{
			error = "mesh stream LOD is out of range";
			return {};
		}
		const MeshStreamLodDescriptor& level = descriptor.lods[lod];
		std::string packedKey = MeshStreamArtifactKey(descriptor.contentKey);
		uint64_t fileSize = 0;
		bool packed = AssetBackend::AssetSize(packedKey, fileSize, true);
		std::string path = packed ? packedKey : ddc.Lookup(descriptor.contentKey, ".mstr");
		std::vector<unsigned char> bytes;
		std::string readError;
		bool ok = packed ? AssetBackend::ReadPackedRange(path, level.chunkOffset, (size_t)level.storedSize, bytes, readError)
			: AssetBackend::ReadAssetRange(path, level.chunkOffset, (size_t)level.storedSize, bytes, readError);
		if (!ok)
		{
			error = readError;
			return {};
		}
		MeshStreamReadResult result = ReadMeshStreamLod(descriptor, lod, bytes.data(), bytes.size());
		error = result.error;
		return result;
	}
}
