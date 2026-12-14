#ifndef _FURY_ASSET_STREAMING_MANAGER_H_
#define _FURY_ASSET_STREAMING_MANAGER_H_

#include <cstdint>
#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Fury/AssetLoader.h"
#include "Fury/AssetStreamingConfig.h"
#include "Fury/RHI/RHITypes.h"
#include "Macros.h"

namespace fury
{
	enum class AssetStreamKind : uint8_t
	{
		Texture = 0,
		Mesh = 1
	};

	enum class AssetResidencyState : uint8_t
	{
		Empty,
		LoadingBase,
		BaseReady,
		LoadingDetail,
		Ready,
		Evicted,
		Failed
	};

	struct AssetStreamComponent
	{
		uint64_t sourceOffset = 0;
		uint64_t sourceSize = 0;
		uint32_t width = 0;
		uint32_t height = 0;
	};

	struct AssetStreamLevel
	{
		uint64_t sourceOffset = 0;
		uint64_t sourceSize = 0;
		uint64_t cpuBytes = 0;
		uint64_t rhiBytes = 0;
		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t codec = 0;
		uint32_t vertexLayout = 0;
		uint32_t vertexCount = 0;
		uint32_t indexCount = 0;
		std::array<unsigned char, 20> integrity = {};
		uint64_t uncompressedSize = 0;
		RHIBufferDesc indexBuffer;
		std::vector<RHIBufferDesc> vertexChannels;
		size_t vertexBytes = 0;
		std::vector<AssetStreamComponent> components;
	};

	struct AssetStreamDescriptor
	{
		std::string canonicalPath;
		AssetStreamKind kind = AssetStreamKind::Texture;
		bool packed = false;
		bool pinned = false;
		bool decodedTexture = false;
		bool streamMesh = false;
		bool srgb = false;
		bool generateMips = true;
		uint32_t baseLevel = 0;
		RHITextureDesc texture;
		RHIBufferDesc vertexBuffer;
		RHIBufferDesc indexBuffer;
		std::vector<RHIBufferDesc> vertexChannels;
		size_t vertexBytes = 0;
		std::vector<AssetStreamLevel> levels;
	};

	struct AssetStreamRegistration
	{
		std::string key;
		uint64_t generation = 0;
	};

	struct AssetStreamUpload
	{
		AssetStreamUpload() = default;
		AssetStreamUpload(AssetStreamUpload&&) = default;
		AssetStreamUpload& operator=(AssetStreamUpload&&) = default;
		AssetStreamUpload(const AssetStreamUpload&) = delete;
		AssetStreamUpload& operator=(const AssetStreamUpload&) = delete;

		std::shared_ptr<const AssetStreamDescriptor> descriptor;
		AssetStreamRegistration registration;
		uint32_t detail = 0;
		std::vector<unsigned char> bytes;
		std::shared_ptr<const TexturePayload> texturePayload;
		std::shared_ptr<const MeshStreamLodData> meshPayload;
	};

	struct AssetStreamUploadAck
	{
		AssetStreamRegistration registration;
		uint32_t detail = 0;
		uint64_t actualRhiBytes = 0;
		bool success = false;
		std::string error;
	};

	struct AssetResidency
	{
		AssetResidencyState state = AssetResidencyState::Empty;
		uint32_t desiredLevel = 0;
		uint32_t residentFinest = 0;
		uint64_t generation = 0;
		uint64_t lastVisibleFrame = 0;
		uint64_t committedCpuBytes = 0;
		uint64_t committedRhiBytes = 0;
		uint64_t failures = 0;
		float demand = 0.0f;
		bool baseReady = false;
		bool pending = false;
		std::vector<bool> residentLevels;
		std::string lastError;
	};

	struct AssetStreamPoolStats
	{
		uint64_t configuredBytes = 0;
		uint64_t residentBytes = 0;
		uint64_t residentCpuBytes = 0;
		uint64_t residentRhiBytes = 0;
		uint64_t baseBytes = 0;
		uint64_t reservedBytes = 0;
		uint64_t peakBytes = 0;
		uint64_t queuedReadBytes = 0;
		uint64_t queuedUploadBytes = 0;
		size_t queuedReads = 0;
		size_t queuedUploads = 0;
		size_t deferredReleases = 0;
		bool overBudget = false;
	};

	struct AssetStreamCounters
	{
		uint64_t requests = 0;
		uint64_t completions = 0;
		uint64_t promotions = 0;
		uint64_t evictions = 0;
		uint64_t cancellations = 0;
		uint64_t failures = 0;
		uint64_t uploadFailures = 0;
		uint64_t staleResults = 0;
		uint64_t deferredReleases = 0;
	};

	class FURY_API AssetStreamingManager final
	{
	public:

		using UploadHandler = std::function<void(AssetStreamUpload&&)>;
		using WaitUploads = std::function<void()>;
		using ReleaseResidencyHandler = std::function<void(const AssetStreamRegistration&, uint32_t)>;
		using ReleaseAssetHandler = std::function<void(const std::string&)>;

		explicit AssetStreamingManager(AssetLoader& loader = AssetLoader::Get());
		~AssetStreamingManager();

		void Configure(const AssetStreamingConfig& config);
		void ApplyConfiguration(const AssetStreamingConfig& config);
		const AssetStreamingConfig& Configuration() const { return m_Config; }
		void SetUploadHandler(UploadHandler handler, WaitUploads wait = {});
		void SetResidencyHandlers(ReleaseResidencyHandler release, ReleaseAssetHandler releaseAsset);

		AssetStreamRegistration RegisterAsset(AssetStreamDescriptor descriptor,
			const std::shared_ptr<void>& association = {});
		void UnregisterAsset(const std::string& key);

		void RecordDemand(const AssetStreamRegistration& registration, uint32_t desiredLevel,
			float coverage, bool visible, uint64_t frame, float time);
		void Pump(float time);
		void AcknowledgeUpload(const AssetStreamUploadAck& ack);
		void CompleteFrame(uint64_t frame);
		bool ReleaseResidency(const AssetStreamRegistration& registration, uint32_t detail);

		void Pause() { m_Paused = true; }
		void Resume() { m_Paused = false; }
		bool Paused() const { return m_Paused; }
		void ForceFullDetail(bool enabled) { m_ForceFullDetail = enabled; }
		bool FullDetailForced() const { return m_ForceFullDetail; }

		void ResizePools(bool separate, uint64_t sharedMiB, uint64_t textureMiB, uint64_t meshMiB);
		bool IsIdle() const;
		void WaitForIdle();
		void FlushStreaming(bool fullDetail = false);
		void Shutdown();

		AssetResidency Residency(const std::string& key) const;
		AssetStreamPoolStats PoolStats(AssetStreamKind kind) const;
		AssetStreamCounters Counters() const { return m_Counters; }
		bool ReconcileAccounting() const;

		static std::string MakeKey(AssetStreamKind kind, const std::string& canonicalPath);

	private:

		struct Record
		{
			std::shared_ptr<const AssetStreamDescriptor> descriptor;
			std::weak_ptr<void> association;
			AssetStreamRegistration registration;
			uint32_t desiredLevel = 0;
			AssetResidencyState state = AssetResidencyState::Empty;
			uint64_t lastUsedFrame = 0;
			uint64_t lastVisibleFrame = 0;
			float lastVisibleTime = 0.0f;
			float demand = 0.0f;
			float nextRetryTime = 0.0f;
			bool visible = false;
			bool evicted = false;
			uint64_t failures = 0;
			std::string lastError;
			std::vector<bool> resident;
			std::vector<bool> readPending;
			std::vector<bool> uploadQueued;
			std::vector<bool> uploadPending;
			std::vector<uint64_t> requestKeys;
			std::vector<uint64_t> reserved;
			std::vector<uint64_t> cpuBytes;
			std::vector<uint64_t> rhiBytes;
			std::vector<uint64_t> uploadBytes;
			std::vector<float> residentSince;
		};

		struct QueuedUpload
		{
			Record* record = nullptr;
			uint32_t detail = 0;
			std::vector<unsigned char> bytes;
			std::shared_ptr<const TexturePayload> texturePayload;
			std::shared_ptr<const MeshStreamLodData> meshPayload;
			int priority = 0;
			uint64_t sequence = 0;
		};

		struct DeferredRelease
		{
			std::string key;
			uint64_t generation = 0;
			uint32_t detail = 0;
			uint64_t readyFrame = 0;
		};

		Record* Find(const AssetStreamRegistration& registration);
		Record* FindGeneration(uint64_t generation);
		const Record* FindGeneration(uint64_t generation) const;
		void ScheduleRecord(Record& record);
		bool ScheduleLevel(Record& record, uint32_t detail, bool mandatory);
		bool EnsureCapacity(Record& record, uint32_t detail, bool mandatory);
		bool EvictOne(AssetStreamKind pool, float incomingDemand, bool mandatory, const Record* incoming = nullptr);
		void EvictLevel(Record& record, uint32_t detail);
		void ReleaseReservation(Record& record, uint32_t detail);
		void ApplyResult(AssetLoader::ReadResult&& result);
		void ApplyAck(const AssetStreamUploadAck& ack);
		void SubmitUploads();
		void UpdateState(Record& record);
		void RetireFrames();
		bool BaseReady(const Record& record) const;
		uint32_t ResidentFinest(const Record& record) const;
		bool Pending(const Record& record) const;
		bool PoolMatches(AssetStreamKind recordKind, AssetStreamKind pool) const;
		size_t KindIndex(AssetStreamKind kind) const { return kind == AssetStreamKind::Texture ? 0 : 1; }
		float FailureBackoff(const Record& record) const;

		AssetLoader& m_Loader;
		AssetStreamingConfig m_Config;
		UploadHandler m_UploadHandler;
		WaitUploads m_WaitUploads;
		ReleaseResidencyHandler m_ReleaseResidency;
		ReleaseAssetHandler m_ReleaseAsset;
		std::map<std::string, Record> m_Records;
		std::unordered_map<uint64_t, std::string> m_GenerationKeys;
		std::deque<QueuedUpload> m_UploadQueue;
		std::vector<AssetStreamUploadAck> m_Acks;
		std::deque<DeferredRelease> m_DeferredReleases;
		AssetStreamCounters m_Counters;
		uint64_t m_Committed[2] = {};
		uint64_t m_CommittedCpu[2] = {};
		uint64_t m_CommittedRhi[2] = {};
		uint64_t m_BaseCommitted[2] = {};
		uint64_t m_Reserved[2] = {};
		uint64_t m_Peak[2] = {};
		uint64_t m_PeakShared = 0;
		uint64_t m_NextGeneration = 1;
		uint64_t m_NextRequestKey = 1;
		uint64_t m_NextUploadSequence = 1;
		uint64_t m_QueuedUploadBytes = 0;
		uint64_t m_OutstandingUploadBytes = 0;
		size_t m_OutstandingUploads = 0;
		size_t m_OutstandingReads = 0;
		uint64_t m_Frame = 0;
		float m_Time = 0.0f;
		std::thread::id m_GameThread;
		bool m_Paused = false;
		bool m_ForceFullDetail = false;
		bool m_Flushing = false;
		bool m_ShuttingDown = false;
	};
}

#endif // _FURY_ASSET_STREAMING_MANAGER_H_
