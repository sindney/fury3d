#ifndef _FURY_ASSET_STREAMING_CONFIG_H_
#define _FURY_ASSET_STREAMING_CONFIG_H_

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>

#include "Macros.h"

namespace fury
{
	struct FURY_API AssetStreamingConfig
	{
		bool enabled = true;
		bool separate_pools = false;
		uint64_t pool_mib = 512;
		uint64_t texture_pool_mib = 256;
		uint64_t mesh_pool_mib = 256;
		uint32_t base_texture_size = 64;
		size_t queue_requests = 64;
		uint64_t queue_mib = 256;
		size_t completion_requests = 8;
		uint64_t completion_mib = 64;
		size_t upload_requests = 4;
		uint64_t upload_mib = 64;
		float promote_threshold = 0.65f;
		float evict_threshold = 0.2f;
		float dwell_seconds = 2.0f;
		float hidden_grace_seconds = 10.0f;

		bool Validate(std::string& error) const;
		uint64_t PoolBytes(bool texture) const;
	};

	FURY_API bool SetAssetStreamingOption(AssetStreamingConfig& config,
		const std::string& name, const std::string& value, std::string& error);
	FURY_API bool ApplyAssetStreamingEnvironment(AssetStreamingConfig& config, std::string& error,
		const std::set<std::string>* skip = nullptr);
	FURY_API const char* const* AssetStreamingOptionNames(size_t& count);
}

#endif // _FURY_ASSET_STREAMING_CONFIG_H_
