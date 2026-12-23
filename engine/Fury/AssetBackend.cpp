#include "AssetBackend.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <unordered_set>

#include "Fury/AssetLoader.h"
#include "Fury/FileUtil.h"
#include "Fury/Log.h"
#include "Fury/PakFile.h"

namespace
{
	std::mutex s_MountMutex;

	std::shared_ptr<fury::PakFile> FindPak(const std::vector<std::shared_ptr<fury::PakFile>>& mounts,
		const std::string& path, bool packedKey)
	{
		std::string key = packedKey ? path : fury::FileUtil::ToCanonicalAssetKey(path);
		if (key.empty())
			return nullptr;
		for (auto it = mounts.rbegin(); it != mounts.rend(); ++it)
			if ((*it)->HasEntry(key))
				return *it;
		return nullptr;
	}

	std::string EntryKey(const std::string& path, bool packedKey)
	{
		return packedKey ? path : fury::FileUtil::ToCanonicalAssetKey(path);
	}
}

namespace fury
{
	std::vector<std::shared_ptr<PakFile>> AssetBackend::m_Mounts;

	AssetBackendSession::AssetBackendSession()
	{
		std::lock_guard<std::mutex> lock(s_MountMutex);
		m_Mounts = AssetBackend::m_Mounts;
	}

	std::unique_ptr<AssetBackendSession> AssetBackend::CreateSession()
	{
		return std::make_unique<AssetBackendSession>();
	}

	bool AssetBackendSession::ReadAssetBytes(const std::string& resolvedPath,
		std::vector<unsigned char>& out, std::string& error)
	{
		out.clear();
		error.clear();
		std::string key = EntryKey(resolvedPath, false);
		std::shared_ptr<PakFile> pak = FindPak(m_Mounts, resolvedPath, false);
		if (pak)
			return pak->ReadEntry(key, out, error);

		std::ifstream stream(resolvedPath, std::ios::binary);
		if (!stream)
		{
			error = "cannot open '" + resolvedPath + "'";
			return false;
		}
		stream.seekg(0, std::ios::end);
		std::streamoff size = stream.tellg();
		if (size < 0 || (uint64_t)size > std::numeric_limits<size_t>::max())
		{
			error = "invalid file size for '" + resolvedPath + "'";
			return false;
		}
		stream.seekg(0, std::ios::beg);
		out.resize((size_t)size);
		if (size > 0)
			stream.read((char*)out.data(), size);
		if (!stream && !stream.eof())
		{
			error = "failed reading '" + resolvedPath + "'";
			out.clear();
			return false;
		}
		return true;
	}

	bool AssetBackendSession::ReadAssetRange(const std::string& resolvedPath, uint64_t offset, size_t count,
		std::vector<unsigned char>& out, std::string& error)
	{
		out.clear();
		error.clear();
		std::shared_ptr<PakFile> pak = FindPak(m_Mounts, resolvedPath, false);
		if (pak)
			return pak->ReadRange(EntryKey(resolvedPath, false), offset, count, out, error);

		std::ifstream stream(resolvedPath, std::ios::binary);
		if (!stream)
		{
			error = "cannot open '" + resolvedPath + "'";
			return false;
		}
		stream.seekg(0, std::ios::end);
		std::streamoff end = stream.tellg();
		if (end < 0 || offset > (uint64_t)end || count > (uint64_t)end - offset)
		{
			error = "range outside '" + resolvedPath + "'";
			return false;
		}
		stream.seekg((std::streamoff)offset);
		out.resize(count);
		if (count > 0)
			stream.read((char*)out.data(), (std::streamsize)count);
		if (!stream)
		{
			error = "failed reading range from '" + resolvedPath + "'";
			out.clear();
			return false;
		}
		return true;
	}

	bool AssetBackendSession::ReadPackedBytes(const std::string& key,
		std::vector<unsigned char>& out, std::string& error)
	{
		out.clear();
		error.clear();
		std::shared_ptr<PakFile> pak = FindPak(m_Mounts, key, true);
		if (!pak)
		{
			error = "packed entry '" + key + "' not found";
			return false;
		}
		return pak->ReadEntry(key, out, error);
	}

	bool AssetBackendSession::ReadPackedRange(const std::string& key, uint64_t offset, size_t count,
		std::vector<unsigned char>& out, std::string& error)
	{
		out.clear();
		error.clear();
		std::shared_ptr<PakFile> pak = FindPak(m_Mounts, key, true);
		if (!pak)
		{
			error = "packed entry '" + key + "' not found";
			return false;
		}
		return pak->ReadRange(key, offset, count, out, error);
	}

	bool AssetBackendSession::AssetSize(const std::string& resolvedPath, uint64_t& size, bool packedKey)
	{
		size = 0;
		std::shared_ptr<PakFile> pak = FindPak(m_Mounts, resolvedPath, packedKey);
		if (pak)
			return pak->EntrySize(EntryKey(resolvedPath, packedKey), size);
		if (packedKey)
			return false;
		std::error_code ec;
		size = std::filesystem::file_size(resolvedPath, ec);
		return !ec;
	}

	bool AssetBackend::ReadAssetBytes(const std::string& resolvedPath, std::vector<unsigned char>& out)
	{
		if (AssetLoader::Get().IsUp() && AssetLoader::Get().TakePrefetched(resolvedPath, out))
			return true;
		AssetBackendSession session;
		std::string error;
		if (session.ReadAssetBytes(resolvedPath, out, error))
			return true;
		if (FindPak(session.m_Mounts, resolvedPath, false))
			FURYE << error;
		return false;
	}

	bool AssetBackend::ReadAssetRange(const std::string& resolvedPath, uint64_t offset, size_t count,
		std::vector<unsigned char>& out, std::string& error)
	{
		AssetBackendSession session;
		return session.ReadAssetRange(resolvedPath, offset, count, out, error);
	}

	bool AssetBackend::ReadPackedBytes(const std::string& key, std::vector<unsigned char>& out)
	{
		AssetBackendSession session;
		std::string error;
		if (session.ReadPackedBytes(key, out, error))
			return true;
		if (FindPak(session.m_Mounts, key, true))
			FURYE << error;
		return false;
	}

	bool AssetBackend::ReadPackedRange(const std::string& key, uint64_t offset, size_t count,
		std::vector<unsigned char>& out, std::string& error)
	{
		AssetBackendSession session;
		return session.ReadPackedRange(key, offset, count, out, error);
	}

	bool AssetBackend::AssetExists(const std::string& resolvedPath)
	{
		AssetBackendSession session;
		if (FindPak(session.m_Mounts, resolvedPath, false))
			return true;
		std::ifstream stream(resolvedPath);
		return stream.good();
	}

	bool AssetBackend::AssetSize(const std::string& resolvedPath, uint64_t& size, bool packedKey)
	{
		AssetBackendSession session;
		return session.AssetSize(resolvedPath, size, packedKey);
	}

	bool AssetBackend::MountPak(const std::string& pakPath, std::string& error)
	{
		AssetLoader& loader = AssetLoader::Get();
		bool restart = loader.IsUp();
		if (restart)
		{
			loader.Flush();
			if (loader.PendingCount() != 0)
			{
				error = "consume streamed results before changing pak mounts";
				return false;
			}
			loader.Shutdown();
		}
		std::shared_ptr<PakFile> pak = PakFile::Mount(pakPath, error);
		if (!pak)
		{
			if (restart)
			{
#if PLATFORM_EMSCRIPTEN
				loader.Initialize(0);
#else
				loader.Initialize();
#endif
			}
			return false;
		}
		{
			std::lock_guard<std::mutex> lock(s_MountMutex);
			m_Mounts.push_back(pak);
		}
		if (restart)
		{
#if PLATFORM_EMSCRIPTEN
			loader.Initialize(0);
#else
			loader.Initialize();
#endif
		}
		return true;
	}

	void AssetBackend::UnmountAll()
	{
		AssetLoader::Get().Shutdown();
		std::lock_guard<std::mutex> lock(s_MountMutex);
		m_Mounts.clear();
	}

	bool AssetBackend::HasMountedPak()
	{
		std::lock_guard<std::mutex> lock(s_MountMutex);
		return !m_Mounts.empty();
	}

	std::vector<std::shared_ptr<PakFile>> AssetBackend::MountedPaks()
	{
		std::lock_guard<std::mutex> lock(s_MountMutex);
		return m_Mounts;
	}

	std::vector<std::string> AssetBackend::ListPackedKeys(const std::string& prefix)
	{
		std::vector<std::shared_ptr<PakFile>> mounts;
		{
			std::lock_guard<std::mutex> lock(s_MountMutex);
			mounts = m_Mounts;
		}
		std::unordered_set<std::string> keys;
		for (const auto& mount : mounts)
			for (const auto& key : mount->ListKeys())
				if (key.compare(0, prefix.size(), prefix) == 0)
					keys.insert(key);
		std::vector<std::string> out(keys.begin(), keys.end());
		std::sort(out.begin(), out.end());
		return out;
	}

	std::string AssetBackend::MountedBootEntry()
	{
		std::lock_guard<std::mutex> lock(s_MountMutex);
		return m_Mounts.empty() ? "" : m_Mounts.back()->BootEntry();
	}

	std::string AssetBackend::DescribeSource(const std::string& resolvedPath)
	{
		AssetBackendSession session;
		std::shared_ptr<PakFile> pak = FindPak(session.m_Mounts, resolvedPath, false);
		return pak ? "pak(" + pak->Path() + ")" : "disk";
	}
}
