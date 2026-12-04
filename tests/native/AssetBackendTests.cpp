#include "Fury/AssetBackend.h"
#include "Fury/AssetLoader.h"
#include "Fury/PakFile.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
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

	std::vector<unsigned char> ReadFile(const std::filesystem::path& path)
	{
		std::ifstream stream(path, std::ios::binary);
		return std::vector<unsigned char>(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
	}

	void WriteFile(const std::filesystem::path& path, const std::vector<unsigned char>& bytes)
	{
		std::ofstream stream(path, std::ios::binary | std::ios::trunc);
		stream.write((const char*)bytes.data(), (std::streamsize)bytes.size());
	}

	std::vector<unsigned char> Slice(const std::vector<unsigned char>& bytes, size_t offset, size_t count)
	{
		return std::vector<unsigned char>(bytes.begin() + offset, bytes.begin() + offset + count);
	}

	void WriteU32(std::vector<unsigned char>& bytes, size_t offset, uint32_t value)
	{
		for (size_t i = 0; i < 4; ++i)
			bytes[offset + i] = (unsigned char)(value >> (i * 8));
	}

	void TestRanges(const std::filesystem::path& root)
	{
		std::vector<unsigned char> source(200000);
		for (size_t i = 0; i < source.size(); ++i)
			source[i] = (unsigned char)((i * 31 + i / 251) & 0xff);
		WriteFile(root / "loose.bin", source);

		auto writer = PakWriter::Create((root / "data.pak").string());
		CHECK(writer != nullptr);
		CHECK(writer->AddEntry("compressed.bin", source, true));
		CHECK(writer->AddEntry("raw.bin", source, false));
		std::string error;
		CHECK(writer->Finish(error));
		auto pak = PakFile::Mount((root / "data.pak").string(), error);
		CHECK(pak != nullptr);
		if (!pak)
			return;

		std::vector<unsigned char> whole;
		CHECK(pak->ReadEntry("compressed.bin", whole, error));
		CHECK(whole == source);
		CHECK(pak->ReadEntry("raw.bin", whole, error));
		CHECK(whole == source);
		uint64_t size = 0;
		CHECK(pak->EntrySize("compressed.bin", size));
		CHECK(size == source.size());

		const size_t offsets[] = { 0, 1, 65530, 65536, 131071, 199999 };
		const size_t counts[] = { 1, 100, 100, 65536, 100, 1 };
		for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i)
		{
			std::vector<unsigned char> range;
			CHECK(pak->ReadRange("compressed.bin", offsets[i], counts[i], range, error));
			CHECK(range == Slice(source, offsets[i], counts[i]));
			CHECK(pak->ReadRange("raw.bin", offsets[i], counts[i], range, error));
			CHECK(range == Slice(source, offsets[i], counts[i]));
			CHECK(AssetBackend::ReadAssetRange((root / "loose.bin").string(), offsets[i], counts[i], range, error));
			CHECK(range == Slice(source, offsets[i], counts[i]));
		}
		std::vector<unsigned char> range(8, 1);
		CHECK(pak->ReadRange("compressed.bin", source.size(), 0, range, error));
		CHECK(range.empty());
		CHECK(!pak->ReadRange("compressed.bin", source.size() + 1, 1, range, error));
		CHECK(range.empty());
		CHECK(!pak->ReadRange("compressed.bin", source.size() - 1, 2, range, error));
		CHECK(range.empty());
		CHECK(!AssetBackend::ReadAssetRange((root / "loose.bin").string(), source.size() - 1, 2, range, error));
		CHECK(range.empty());
	}

	void TestCorruptBlockAndLegacy(const std::filesystem::path& root)
	{
		std::vector<unsigned char> corrupted = ReadFile(root / "data.pak");
		CHECK(corrupted.size() > 100);
		corrupted[3] ^= 0x5a;
		WriteFile(root / "corrupt.pak", corrupted);
		std::string error;
		auto pak = PakFile::Mount((root / "corrupt.pak").string(), error);
		CHECK(pak != nullptr);
		if (!pak)
			return;
		std::vector<unsigned char> range;
		CHECK(!pak->ReadRange("compressed.bin", 0, 100, range, error));
		CHECK(range.empty());
		CHECK(pak->ReadRange("compressed.bin", 65536, 100, range, error));
		CHECK(range.size() == 100);
		std::vector<unsigned char> whole;
		CHECK(!pak->ReadEntry("compressed.bin", whole, error));

		std::vector<unsigned char> legacySource(1000, 42);
		auto legacyWriter = PakWriter::Create((root / "legacy-v2.pak").string());
		CHECK(legacyWriter->AddEntry("raw.bin", legacySource, false));
		CHECK(legacyWriter->Finish(error));
		std::vector<unsigned char> legacy = ReadFile(root / "legacy-v2.pak");
		WriteU32(legacy, legacy.size() - 52 + 8, 1);
		WriteFile(root / "legacy.pak", legacy);
		auto old = PakFile::Mount((root / "legacy.pak").string(), error);
		CHECK(old != nullptr);
		if (old)
		{
			CHECK(old->ReadEntry("raw.bin", whole, error));
			CHECK(whole == legacySource);
			CHECK(!old->ReadRange("raw.bin", 0, 100, range, error));
			CHECK(error.find("repackaging") != std::string::npos);
		}
		WriteU32(legacy, legacy.size() - 52 + 8, 99);
		WriteFile(root / "future.pak", legacy);
		CHECK(!PakFile::Mount((root / "future.pak").string(), error));
		CHECK(error.find("supported versions 1-2") != std::string::npos);
	}

	void TestSyncAsyncEquivalence(const std::filesystem::path& root)
	{
		std::string error;
		AssetBackend::UnmountAll();
		AssetLoader& loader = AssetLoader::Get();
		loader.Initialize();
		CHECK(AssetBackend::MountPak((root / "data.pak").string(), error));
		CHECK(loader.IsUp());
		AssetLoader::ReadRequest request;
		request.path = "compressed.bin";
		request.offset = 65530;
		request.size = 100;
		request.estimatedBytes = 100;
		request.packed = true;
		request.key = 42;
		request.generation = 9;
		CHECK(loader.SubmitRead(std::move(request)));
		loader.Flush();
		std::vector<AssetLoader::ReadResult> results;
		CHECK(loader.TakeResults(results) == 1);
		std::vector<unsigned char> sync;
		CHECK(AssetBackend::ReadPackedRange("compressed.bin", 65530, 100, sync, error));
		CHECK(results.size() == 1);
		if (results.size() == 1)
		{
			CHECK(results[0].Succeeded());
			CHECK(results[0].bytes == sync);
			CHECK(results[0].request.key == 42);
			CHECK(results[0].request.generation == 9);
		}
		loader.Shutdown();
		AssetBackend::UnmountAll();
	}
}

int main()
{
	auto stamp = std::chrono::high_resolution_clock::now().time_since_epoch().count();
	std::filesystem::path root = std::filesystem::temp_directory_path() /
		("fury_asset_backend_tests_" + std::to_string(stamp));
	std::filesystem::create_directories(root);
	TestRanges(root);
	TestCorruptBlockAndLegacy(root);
	TestSyncAsyncEquivalence(root);
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	if (failures != 0)
	{
		std::cerr << failures << " asset backend checks failed" << std::endl;
		return 1;
	}
	std::cout << "Asset backend tests passed" << std::endl;
	return 0;
}
