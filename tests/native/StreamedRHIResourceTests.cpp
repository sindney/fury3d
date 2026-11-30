#include "Fury/StreamedRHIResources.h"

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

	StreamedRHIGeneration Generation(const std::string& key, uint64_t generation, uint32_t detail, uint64_t bytes)
	{
		auto result = std::make_shared<StreamedRHIResourceGeneration>();
		result->registration.key = key;
		result->registration.generation = generation;
		result->detail = detail;
		result->rhiBytes = bytes;
		return result;
	}

	void TestTableAndSnapshots()
	{
		StreamedRHIResourceTable table;
		auto first = Generation("texture:a", 1, 0, 100);
		auto second = Generation("texture:a", 1, 0, 200);
		CHECK(table.Current("texture:a", 0) == nullptr);
		CHECK(table.Publish(first) == nullptr);
		CHECK(table.Current("texture:a", 0) == first);
		std::vector<StreamedRHIGeneration> snapshot = table.Snapshot("texture:a");
		CHECK(snapshot.size() == 1 && snapshot[0] == first);
		StreamedRHIGeneration old = table.Publish(second);
		CHECK(old == first);
		CHECK(table.Current("texture:a", 0) == second);
		CHECK(table.Size() == 1);
		CHECK(snapshot[0] == first);
		AssetStreamRegistration wrong = second->registration;
		wrong.generation = 2;
		CHECK(table.Remove(wrong, 0) == nullptr);
		CHECK(table.Current("texture:a", 0) == second);
		CHECK(table.Remove(second->registration, 0) == second);
		CHECK(table.Current("texture:a", 0) == nullptr);
		CHECK(table.Size() == 0);
	}

	void TestRetirement()
	{
		StreamedRHIRetirement retirement;
		std::vector<StreamedRHIGeneration> released;
		retirement.SetReleaseHandler([&](StreamedRHIGeneration generation) { released.push_back(std::move(generation)); });
		auto old = Generation("mesh:a", 1, 0, 100);
		retirement.Retire(old, 5);
		retirement.CompleteFrame(5);
		CHECK(retirement.Pending() == 1);
		CHECK(released.empty());
		retirement.CompleteFrame(6);
		CHECK(retirement.Pending() == 0);
		CHECK(released.size() == 1 && released[0] == old);

		for (uint64_t frame = 0; frame < 1000; ++frame)
		{
			retirement.Retire(Generation("mesh:a", 1, 0, frame), frame);
			retirement.CompleteFrame(frame + 1);
			CHECK(retirement.Pending() == 0);
		}
		CHECK(released.size() == 1001);
	}

	void TestEstimates()
	{
		RHITextureDesc desc;
		desc.Format = TextureFormat::RGBA8;
		desc.Width = 4;
		desc.Height = 4;
		desc.MipLevels = 3;
		CHECK(EstimateStreamedTextureBytes(desc) == 84);
		desc.Format = TextureFormat::BC7_UNORM;
		desc.Width = 8;
		desc.Height = 8;
		desc.MipLevels = 2;
		CHECK(EstimateStreamedTextureBytes(desc) == 80);
		CHECK(desc.Sampler.BaseMipLevel == 0);
		CHECK(desc.Sampler.MaxMipLevel == -1);
	}
}

int main()
{
	TestTableAndSnapshots();
	TestRetirement();
	TestEstimates();
	if (failures != 0)
	{
		std::cerr << failures << " streamed RHI checks failed" << std::endl;
		return 1;
	}
	std::cout << "Streamed RHI resource tests passed" << std::endl;
	return 0;
}
