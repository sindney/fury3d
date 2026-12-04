#include "AssetStreamingConfig.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace
{
	const char* kNames[] = {
		"streaming",
		"streaming_separate_pools",
		"streaming_pool_mib",
		"streaming_texture_pool_mib",
		"streaming_mesh_pool_mib",
		"streaming_base_texture_size",
		"streaming_queue_requests",
		"streaming_queue_mib",
		"streaming_completion_requests",
		"streaming_completion_mib",
		"streaming_upload_requests",
		"streaming_upload_mib",
		"streaming_promote_threshold",
		"streaming_evict_threshold",
		"streaming_dwell_seconds",
		"streaming_hidden_grace_seconds"
	};

	bool ParseBool(const std::string& text, bool& value)
	{
		std::string lower = text;
		std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return (char)std::tolower(c); });
		if (lower == "1" || lower == "true" || lower == "on")
		{
			value = true;
			return true;
		}
		if (lower == "0" || lower == "false" || lower == "off")
		{
			value = false;
			return true;
		}
		return false;
	}

	bool ParseU64(const std::string& text, uint64_t& value)
	{
		if (text.empty() || text[0] == '-')
			return false;
		char* end = nullptr;
		errno = 0;
		unsigned long long parsed = std::strtoull(text.c_str(), &end, 10);
		if (errno != 0 || end != text.c_str() + text.size())
			return false;
		value = (uint64_t)parsed;
		return true;
	}

	bool ParseFloat(const std::string& text, float& value)
	{
		char* end = nullptr;
		errno = 0;
		float parsed = std::strtof(text.c_str(), &end);
		if (text.empty() || errno != 0 || end != text.c_str() + text.size() || !std::isfinite(parsed))
			return false;
		value = parsed;
		return true;
	}

	bool ValidBytes(uint64_t mib)
	{
		return mib <= std::numeric_limits<uint64_t>::max() / (1024ull * 1024);
	}
}

namespace fury
{
	bool AssetStreamingConfig::Validate(std::string& error) const
	{
		error.clear();
		auto require = [&](bool condition, const char* message)
		{
			if (condition)
				return true;
			error = message;
			return false;
		};
		if (!require(ValidBytes(pool_mib) && pool_mib > 0, "streaming_pool_mib must be positive and representable") ||
			!require(ValidBytes(texture_pool_mib) && texture_pool_mib > 0, "streaming_texture_pool_mib must be positive and representable") ||
			!require(ValidBytes(mesh_pool_mib) && mesh_pool_mib > 0, "streaming_mesh_pool_mib must be positive and representable") ||
			!require(base_texture_size > 0 && base_texture_size <= 16384, "streaming_base_texture_size must be in 1..16384") ||
			!require(queue_requests > 0, "streaming_queue_requests must be positive") ||
			!require(queue_mib > 0 && ValidBytes(queue_mib), "streaming_queue_mib must be positive and representable") ||
			!require(completion_requests > 0, "streaming_completion_requests must be positive") ||
			!require(completion_mib > 0 && ValidBytes(completion_mib), "streaming_completion_mib must be positive and representable") ||
			!require(upload_requests > 0, "streaming_upload_requests must be positive") ||
			!require(upload_mib > 0 && ValidBytes(upload_mib), "streaming_upload_mib must be positive and representable") ||
			!require(std::isfinite(promote_threshold) && promote_threshold >= 0.0f && promote_threshold <= 1.0f,
				"streaming_promote_threshold must be in 0..1") ||
			!require(std::isfinite(evict_threshold) && evict_threshold >= 0.0f && evict_threshold <= promote_threshold,
				"streaming_evict_threshold must be in 0..promote_threshold") ||
			!require(std::isfinite(dwell_seconds) && dwell_seconds >= 0.0f, "streaming_dwell_seconds must be non-negative") ||
			!require(std::isfinite(hidden_grace_seconds) && hidden_grace_seconds >= 0.0f,
				"streaming_hidden_grace_seconds must be non-negative"))
			return false;
		return true;
	}

	uint64_t AssetStreamingConfig::PoolBytes(bool texture) const
	{
		uint64_t mib = separate_pools ? (texture ? texture_pool_mib : mesh_pool_mib) : pool_mib;
		return mib * 1024ull * 1024;
	}

	bool SetAssetStreamingOption(AssetStreamingConfig& config, const std::string& name,
		const std::string& value, std::string& error)
	{
		error.clear();
		bool boolean = false;
		uint64_t integer = 0;
		float floating = 0.0f;
		if (name == "streaming" || name == "streaming_separate_pools")
		{
			if (!ParseBool(value, boolean))
				error = name + " expects 0 or 1";
			else if (name == "streaming")
				config.enabled = boolean;
			else
				config.separate_pools = boolean;
			return error.empty();
		}
		if (name == "streaming_promote_threshold" || name == "streaming_evict_threshold" ||
			name == "streaming_dwell_seconds" || name == "streaming_hidden_grace_seconds")
		{
			if (!ParseFloat(value, floating))
				error = name + " expects a finite number";
			else if (name == "streaming_promote_threshold")
				config.promote_threshold = floating;
			else if (name == "streaming_evict_threshold")
				config.evict_threshold = floating;
			else if (name == "streaming_dwell_seconds")
				config.dwell_seconds = floating;
			else
				config.hidden_grace_seconds = floating;
			return error.empty();
		}

		bool known = false;
		for (const char* candidate : kNames)
			known = known || name == candidate;
		if (!known)
		{
			error = "unknown streaming option '" + name + "'";
			return false;
		}
		if (!ParseU64(value, integer))
		{
			error = name + " expects a non-negative integer";
			return false;
		}
		if (name == "streaming_pool_mib") config.pool_mib = integer;
		else if (name == "streaming_texture_pool_mib") config.texture_pool_mib = integer;
		else if (name == "streaming_mesh_pool_mib") config.mesh_pool_mib = integer;
		else if (name == "streaming_base_texture_size")
		{
			if (integer > std::numeric_limits<uint32_t>::max())
			{
				error = name + " is too large";
				return false;
			}
			config.base_texture_size = (uint32_t)integer;
		}
		else
		{
			if ((name == "streaming_queue_requests" || name == "streaming_completion_requests" ||
				name == "streaming_upload_requests") && integer > std::numeric_limits<size_t>::max())
			{
				error = name + " is too large";
				return false;
			}
			if (name == "streaming_queue_requests") config.queue_requests = (size_t)integer;
			else if (name == "streaming_queue_mib") config.queue_mib = integer;
			else if (name == "streaming_completion_requests") config.completion_requests = (size_t)integer;
			else if (name == "streaming_completion_mib") config.completion_mib = integer;
			else if (name == "streaming_upload_requests") config.upload_requests = (size_t)integer;
			else if (name == "streaming_upload_mib") config.upload_mib = integer;
		}
		return true;
	}

	const char* const* AssetStreamingOptionNames(size_t& count)
	{
		count = sizeof(kNames) / sizeof(kNames[0]);
		return kNames;
	}

	bool ApplyAssetStreamingEnvironment(AssetStreamingConfig& config, std::string& error,
		const std::set<std::string>* skip)
	{
		error.clear();
		for (const char* name : kNames)
		{
			if (skip && skip->find(name) != skip->end())
				continue;
			std::string environment = "FURY_";
			for (const char* c = name; *c; ++c)
				environment.push_back((char)std::toupper((unsigned char)*c));
			if (const char* value = std::getenv(environment.c_str()))
			{
				if (!SetAssetStreamingOption(config, name, value, error))
				{
					error = environment + ": " + error;
					return false;
				}
			}
		}
		return config.Validate(error);
	}
}
