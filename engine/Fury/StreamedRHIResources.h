#ifndef _FURY_STREAMED_RHI_RESOURCES_H_
#define _FURY_STREAMED_RHI_RESOURCES_H_

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "Fury/AssetStreamingManager.h"
#include "Fury/RHI/RHITypes.h"
#include "Macros.h"

namespace fury
{
	struct StreamedRHIResourceGeneration
	{
		AssetStreamRegistration registration;
		uint32_t detail = 0;
		uint64_t rhiBytes = 0;
		RHITextureRef texture;
		RHIBufferRef vertexBuffer;
		RHIBufferRef indexBuffer;
		std::vector<RHIBufferRef> vertexBuffers;
	};

	using StreamedRHIGeneration = std::shared_ptr<const StreamedRHIResourceGeneration>;

	class FURY_API StreamedRHIResourceTable final
	{
	public:

		StreamedRHIGeneration Current(const std::string& key, uint32_t detail) const;
		std::vector<StreamedRHIGeneration> Snapshot(const std::string& key) const;
		StreamedRHIGeneration Publish(const StreamedRHIGeneration& generation);
		StreamedRHIGeneration PublishAt(const AssetStreamRegistration& registration, uint32_t detail,
			const StreamedRHIGeneration& generation);
		StreamedRHIGeneration Remove(const AssetStreamRegistration& registration, uint32_t detail);
		std::vector<StreamedRHIGeneration> RemoveAsset(const std::string& key);
		std::vector<StreamedRHIGeneration> RemoveAll();
		size_t Size() const { return m_Size; }

	private:

		std::map<std::string, std::map<uint32_t, StreamedRHIGeneration>> m_Generations;
		size_t m_Size = 0;
	};

	class FURY_API StreamedRHIRetirement final
	{
	public:

		using ReleaseHandler = std::function<void(StreamedRHIGeneration)>;

		StreamedRHIRetirement();
		void SetReleaseHandler(ReleaseHandler handler);
		void Retire(StreamedRHIGeneration generation, uint64_t currentFrame);
		void CompleteFrame(uint64_t frame);
		size_t Pending() const { return m_Pending.size(); }

	private:

		struct PendingRelease
		{
			StreamedRHIGeneration generation;
			uint64_t readyFrame = 0;
		};

		ReleaseHandler m_Release;
		std::deque<PendingRelease> m_Pending;
	};

	class FURY_API StreamedRHIUploadService final
	{
	public:

		explicit StreamedRHIUploadService(AssetStreamingManager& manager);
		~StreamedRHIUploadService();

		void Submit(AssetStreamUpload&& upload);
		void Pump();
		void CompleteFrame(uint64_t frame);
		void ReleaseResidency(const AssetStreamRegistration& registration, uint32_t detail);
		void ReleaseAsset(const std::string& key);
		void WaitForIdle();
		void Shutdown();

		StreamedRHIGeneration Current(const std::string& key, uint32_t detail) const
		{
			return m_Table.Current(key, detail);
		}
		std::vector<StreamedRHIGeneration> Snapshot(const std::string& key) const
		{
			return m_Table.Snapshot(key);
		}
		size_t PendingRetirements() const { return m_Retirement.Pending(); }

	private:

		struct TextureJobLevel
		{
			uint32_t width = 0;
			uint32_t height = 0;
			uint64_t dataOffset = 0;
			uint64_t dataSize = 0;
			std::shared_ptr<const std::vector<unsigned char>> bytes;
		};

		struct TextureJob
		{
			AssetStreamRegistration registration;
			std::shared_ptr<const AssetStreamDescriptor> descriptor;
			uint32_t finestDetail = 0;
			uint32_t ackDetail = 0;
			std::vector<TextureJobLevel> levels;
		};

		struct TextureHistory
		{
			AssetStreamRegistration registration;
			std::shared_ptr<const AssetStreamDescriptor> descriptor;
			std::shared_ptr<const std::vector<unsigned char>> baseBytes;
			std::map<uint32_t, std::shared_ptr<const std::vector<unsigned char>>> highBytes;
		};

		struct Completion
		{
			AssetStreamRegistration registration;
			uint32_t detail = 0;
			uint32_t finestDetail = 0;
			StreamedRHIGeneration generation;
			uint64_t actualRhiBytes = 0;
			bool success = false;
			bool texture = false;
			std::string error;
		};

		void ExecuteUpload(const std::shared_ptr<AssetStreamUpload>& upload);
		std::shared_ptr<TextureJob> BuildTextureJob(const AssetStreamRegistration& registration,
			uint32_t finestDetail, uint32_t ackDetail);
		void ExecuteTexture(const std::shared_ptr<TextureJob>& job);

		AssetStreamingManager& m_Manager;
		StreamedRHIResourceTable m_Table;
		StreamedRHIRetirement m_Retirement;
		std::map<std::string, TextureHistory> m_Textures;
		std::mutex m_MailboxMutex;
		std::vector<Completion> m_Completions;
		uint64_t m_Frame = 0;
		bool m_Shutdown = false;
	};

	FURY_API uint64_t EstimateStreamedTextureBytes(const RHITextureDesc& desc);
}

#endif // _FURY_STREAMED_RHI_RESOURCES_H_
