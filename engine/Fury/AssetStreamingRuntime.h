#ifndef _FURY_ASSET_STREAMING_RUNTIME_H_
#define _FURY_ASSET_STREAMING_RUNTIME_H_

#include <memory>
#include <string>

#include "Fury/AssetStreamingManager.h"
#include "Fury/RHI/RHITypes.h"
#include "Macros.h"

namespace fury
{
	class Texture;
	class Mesh;
	class StreamedRHIUploadService;
	struct FramePacket;

	class FURY_API AssetStreamingRuntime final
	{
	public:

		static void Configure(const AssetStreamingConfig& config);
		static bool ApplyConfiguration(const AssetStreamingConfig& config, std::string& error);
		static void Shutdown();
		static bool Enabled();
		static const AssetStreamingConfig& Configuration();
		static AssetStreamingManager* Manager();
		static StreamedRHIUploadService* Uploads();

		static bool RegisterTexture(const std::shared_ptr<Texture>& texture,
			const std::string& filePath, bool srgb, bool mipMap);
		static void UnregisterTexture(const std::shared_ptr<Texture>& texture);
		static void RecordTextureDemand(const std::shared_ptr<Texture>& texture,
			uint32_t desiredLevel, float coverage, bool visible, uint64_t frame, float time);
		static bool RegisterMesh(const std::shared_ptr<Mesh>& mesh);
		static void RecordMeshDemand(const std::shared_ptr<Mesh>& mesh,
			uint32_t desiredLevel, float coverage, bool visible, uint64_t frame, float time);
		static int SelectMeshLod(const std::shared_ptr<Mesh>& mesh, uint32_t desiredLevel);
		static std::vector<int> ResolveMeshLods(const std::shared_ptr<Mesh>& mesh);
		static bool MaterializeMesh(const std::shared_ptr<Mesh>& mesh, bool preserveContentKey = false);

		static void Pump(float time);
		static void CompleteFrame(uint64_t frame);
		static void Flush(bool fullDetail = false);
		static void RetainFrame(FramePacket& packet);
		static void ActivateFrame(const FramePacket& packet);
		static void DeactivateFrame();
		static RHITextureRef ResolveStreamTexture(const std::string& key, const RHITextureRef& fallback);
	};

	FURY_API std::string ResolveStreamAssetPath(const std::string& filePath);
}

#endif // _FURY_ASSET_STREAMING_RUNTIME_H_
