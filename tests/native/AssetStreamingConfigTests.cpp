#include "Fury/AssetStreamingConfig.h"

#include <cstdlib>
#include <iostream>
#include <set>
#include <string>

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

	void SetEnvironment(const char* name, const char* value)
	{
#if defined(_WIN32)
		if (value)
			_putenv_s(name, value);
		else
			_putenv_s(name, "");
#else
		if (value)
			setenv(name, value, 1);
		else
			unsetenv(name);
#endif
	}

	void TestDefaults()
	{
		AssetStreamingConfig config;
		std::string error;
		CHECK(config.enabled);
		CHECK(!config.separate_pools);
		CHECK(config.pool_mib == 512);
		CHECK(config.texture_pool_mib == 256);
		CHECK(config.mesh_pool_mib == 256);
		CHECK(config.base_texture_size == 64);
		CHECK(config.PoolBytes(true) == 512ull * 1024 * 1024);
		CHECK(config.PoolBytes(false) == 512ull * 1024 * 1024);
		CHECK(config.Validate(error));
		config.separate_pools = true;
		CHECK(config.PoolBytes(true) == 256ull * 1024 * 1024);
		CHECK(config.PoolBytes(false) == 256ull * 1024 * 1024);
	}

	void TestOptionsAndValidation()
	{
		AssetStreamingConfig config;
		std::string error;
		CHECK(SetAssetStreamingOption(config, "streaming", "0", error));
		CHECK(!config.enabled);
		CHECK(SetAssetStreamingOption(config, "streaming_separate_pools", "true", error));
		CHECK(config.separate_pools);
		CHECK(SetAssetStreamingOption(config, "streaming_texture_pool_mib", "128", error));
		CHECK(SetAssetStreamingOption(config, "streaming_mesh_pool_mib", "64", error));
		CHECK(config.PoolBytes(true) == 128ull * 1024 * 1024);
		CHECK(config.PoolBytes(false) == 64ull * 1024 * 1024);
		CHECK(SetAssetStreamingOption(config, "streaming_base_texture_size", "32", error));
		CHECK(config.base_texture_size == 32);
		CHECK(SetAssetStreamingOption(config, "streaming_queue_requests", "12", error));
		CHECK(config.queue_requests == 12);
		CHECK(SetAssetStreamingOption(config, "streaming_upload_mib", "16", error));
		CHECK(config.upload_mib == 16);
		CHECK(SetAssetStreamingOption(config, "streaming_promote_threshold", "0.75", error));
		CHECK(config.promote_threshold > 0.74f && config.promote_threshold < 0.76f);
		CHECK(SetAssetStreamingOption(config, "streaming_evict_threshold", "0.25", error));
		CHECK(config.Validate(error));
		CHECK(!SetAssetStreamingOption(config, "streaming_pool_mib", "-1", error));
		CHECK(!SetAssetStreamingOption(config, "streaming", "maybe", error));
		CHECK(!SetAssetStreamingOption(config, "streaming_unknown", "1", error));
		config.pool_mib = 0;
		CHECK(!config.Validate(error));
		config.pool_mib = 512;
		config.evict_threshold = 0.9f;
		CHECK(!config.Validate(error));
		config.evict_threshold = 0.2f;
		config.dwell_seconds = -1.0f;
		CHECK(!config.Validate(error));
	}

	void TestEnvironment()
	{
		SetEnvironment("FURY_STREAMING_POOL_MIB", "96");
		SetEnvironment("FURY_STREAMING_BASE_TEXTURE_SIZE", "16");
		SetEnvironment("FURY_STREAMING_SEPARATE_POOLS", "1");
		AssetStreamingConfig config;
		std::string error;
		CHECK(ApplyAssetStreamingEnvironment(config, error));
		CHECK(config.pool_mib == 96);
		CHECK(config.base_texture_size == 16);
		CHECK(config.separate_pools);
		std::set<std::string> skip = { "streaming_pool_mib" };
		config.pool_mib = 512;
		CHECK(ApplyAssetStreamingEnvironment(config, error, &skip));
		CHECK(config.pool_mib == 512);
		SetEnvironment("FURY_STREAMING_POOL_MIB", "bad");
		CHECK(!ApplyAssetStreamingEnvironment(config, error));
		SetEnvironment("FURY_STREAMING_POOL_MIB", nullptr);
		SetEnvironment("FURY_STREAMING_BASE_TEXTURE_SIZE", nullptr);
		SetEnvironment("FURY_STREAMING_SEPARATE_POOLS", nullptr);
	}
}

int main()
{
	TestDefaults();
	TestOptionsAndValidation();
	TestEnvironment();
	if (failures != 0)
	{
		std::cerr << failures << " streaming config checks failed" << std::endl;
		return 1;
	}
	std::cout << "Asset streaming config tests passed" << std::endl;
	return 0;
}
