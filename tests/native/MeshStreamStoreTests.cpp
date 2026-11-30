#include "Fury/AssetBackend.h"
#include "Fury/MeshStreamPayloadStore.h"
#include "Fury/PakFile.h"

#include <chrono>
#include <filesystem>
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

	std::vector<MeshStreamLodData> MakeLods()
	{
		MeshStreamLodData lod;
		lod.positions = { 0, 0, 0, 1, 0, 0, 0, 1, 0 };
		lod.indices = { 0, 1, 2 };
		lod.submeshes = { { 0, 3, 0 } };
		lod.bounds = { 0, 0, 0, 1, 1, 0 };
		MeshStreamLodData coarse = lod;
		coarse.threshold = 0.25f;
		return { lod, coarse };
	}
}

int main()
{
	auto stamp = std::chrono::high_resolution_clock::now().time_since_epoch().count();
	std::filesystem::path root = std::filesystem::temp_directory_path() / ("fury_mstr_store_" + std::to_string(stamp));
	std::filesystem::create_directories(root);
	DdcStore ddc((root / "ddc").string());
	MeshStreamDescriptor stored;
	std::string error;
	CHECK(StoreMeshStreamPayload(ddc, MakeLods(), stored, error));
	MeshStreamDescriptor descriptor = LoadMeshStreamDescriptor(stored.contentKey, ddc, error);
	CHECK(error.empty());
	CHECK(descriptor.lods.size() == 2);
	MeshStreamReadResult lod = LoadMeshStreamLod(descriptor, 1, ddc, error);
	CHECK(lod.Valid());
	CHECK(lod.data.threshold == 0.25f);

	auto writer = PakWriter::Create((root / "stream.pak").string());
	std::string source = ddc.PathForKey(stored.contentKey, ".mstr");
	CHECK(writer->AddEntryFromFile(MeshStreamArtifactKey(stored.contentKey), source, true));
	CHECK(writer->Finish(error));
	CHECK(AssetBackend::MountPak((root / "stream.pak").string(), error));
	std::filesystem::remove_all(root / "ddc");
	descriptor = LoadMeshStreamDescriptor(stored.contentKey, ddc, error);
	CHECK(error.empty());
	CHECK(descriptor.lods.size() == 2);
	lod = LoadMeshStreamLod(descriptor, 0, ddc, error);
	CHECK(lod.Valid());
	CHECK(lod.data.indices == std::vector<uint32_t>({ 0, 1, 2 }));
	AssetBackend::UnmountAll();
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	if (failures != 0)
	{
		std::cerr << failures << " mesh stream store checks failed" << std::endl;
		return 1;
	}
	std::cout << "Mesh stream store tests passed" << std::endl;
	return 0;
}
