#ifndef _FURY_ASSET_BACKEND_H_
#define _FURY_ASSET_BACKEND_H_

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Macros.h"

namespace fury
{
	class PakFile;

	class FURY_API AssetBackendSession
	{
	public:

		AssetBackendSession();
		virtual ~AssetBackendSession() = default;

		virtual bool ReadAssetBytes(const std::string& resolvedPath, std::vector<unsigned char>& out, std::string& error);
		virtual bool ReadAssetRange(const std::string& resolvedPath, uint64_t offset, size_t count,
			std::vector<unsigned char>& out, std::string& error);
		virtual bool ReadPackedBytes(const std::string& key, std::vector<unsigned char>& out, std::string& error);
		virtual bool ReadPackedRange(const std::string& key, uint64_t offset, size_t count,
			std::vector<unsigned char>& out, std::string& error);
		virtual bool AssetSize(const std::string& resolvedPath, uint64_t& size, bool packedKey);

	protected:

		friend class AssetBackend;
		std::vector<std::shared_ptr<PakFile>> m_Mounts;
	};

	class FURY_API AssetBackend final
	{
	public:

		static std::unique_ptr<AssetBackendSession> CreateSession();

		static bool ReadAssetBytes(const std::string& resolvedPath, std::vector<unsigned char>& out);
		static bool ReadAssetRange(const std::string& resolvedPath, uint64_t offset, size_t count,
			std::vector<unsigned char>& out, std::string& error);

		static bool ReadPackedBytes(const std::string& key, std::vector<unsigned char>& out);
		static bool ReadPackedRange(const std::string& key, uint64_t offset, size_t count,
			std::vector<unsigned char>& out, std::string& error);

		static bool AssetExists(const std::string& resolvedPath);
		static bool AssetSize(const std::string& resolvedPath, uint64_t& size, bool packedKey = false);

		static bool MountPak(const std::string& pakPath, std::string& error);
		static void UnmountAll();
		static bool HasMountedPak();

		static std::vector<std::shared_ptr<PakFile>> MountedPaks();
		static std::vector<std::string> ListPackedKeys(const std::string& prefix);
		static std::string MountedBootEntry();
		static std::string DescribeSource(const std::string& resolvedPath);

	private:

		friend class AssetBackendSession;
		static std::vector<std::shared_ptr<PakFile>> m_Mounts;
	};
}

#endif // _FURY_ASSET_BACKEND_H_
