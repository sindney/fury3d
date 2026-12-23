#ifndef _FURY_ASSET_LOADER_H_
#define _FURY_ASSET_LOADER_H_

#include <condition_variable>
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Macros.h"

namespace fury
{
	class AssetBackendSession;
	struct TexturePayload;
	struct MeshStreamLodData;

	enum class AssetPayloadKind : uint8_t
	{
		Bytes,
		DecodedTexture,
		MeshLod
	};

	class FURY_API AssetLoader final
	{
	public:

		using DoneCallback = std::function<void(const std::string& path, bool ok)>;
		using SessionFactory = std::function<std::unique_ptr<AssetBackendSession>()>;

		enum class Mode
		{
			Worker,
			Inline
		};

		static constexpr uint64_t WholeAsset = std::numeric_limits<uint64_t>::max();

		struct ReadRequest
		{
			ReadRequest() = default;
			ReadRequest(ReadRequest&&) = default;
			ReadRequest& operator=(ReadRequest&&) = default;
			ReadRequest(const ReadRequest&) = delete;
			ReadRequest& operator=(const ReadRequest&) = delete;

			std::string path;
			uint64_t offset = 0;
			uint64_t size = WholeAsset;
			uint64_t key = 0;
			uint64_t generation = 0;
			uint64_t detail = 0;
			uint64_t estimatedBytes = 0;
			int priority = 0;
			bool packed = false;
			bool cacheResult = false;
			bool cancelRequested = false;
			AssetPayloadKind payloadKind = AssetPayloadKind::Bytes;
			bool srgb = false;
			bool generateMips = true;
			uint64_t uncompressedSize = 0;
			uint32_t codec = 0;
			uint32_t vertexLayout = 0;
			uint32_t vertexCount = 0;
			uint32_t indexCount = 0;
			std::array<unsigned char, 20> integrity = {};
			uint64_t sequence = 0;
			DoneCallback callback;
		};

		struct ReadResult
		{
			ReadResult() = default;
			ReadResult(ReadResult&&) = default;
			ReadResult& operator=(ReadResult&&) = default;
			ReadResult(const ReadResult&) = delete;
			ReadResult& operator=(const ReadResult&) = delete;

			ReadRequest request;
			std::vector<unsigned char> bytes;
			std::shared_ptr<const TexturePayload> texturePayload;
			std::shared_ptr<const MeshStreamLodData> meshPayload;
			uint64_t stagingBytes = 0;
			std::string error;
			bool cancelled = false;

			bool Succeeded() const { return !cancelled && error.empty(); }
		};

		struct Limits
		{
			size_t maxRequests = 256;
			uint64_t maxPendingBytes = 256ull * 1024 * 1024;
			uint64_t maxCacheBytes = 256ull * 1024 * 1024;
		};

		struct Stats
		{
			size_t queuedRequests = 0;
			size_t activeRequests = 0;
			size_t completedRequests = 0;
			size_t pendingRequests = 0;
			uint64_t pendingBytes = 0;
			uint64_t cachedBytes = 0;
			uint64_t duplicateRequests = 0;
			uint64_t cancelledRequests = 0;
			uint64_t rejectedRequests = 0;
		};

		AssetLoader();
		explicit AssetLoader(SessionFactory sessionFactory);

		static AssetLoader& Get();

		~AssetLoader();

		void Initialize(int workers = 1);
		void Initialize(const Limits& limits, Mode mode = Mode::Worker);
		void Shutdown();
		bool IsUp() const;
		Mode GetMode() const;

		void Submit(const std::string& resolvedPath, int priority, DoneCallback cb);
		void Prefetch(const std::string& resolvedPath, int priority = 0);

		bool SubmitRead(ReadRequest request);
		void Cancel(uint64_t key, uint64_t generation);
		void CancelGeneration(uint64_t generation);

		size_t TakeResults(std::vector<ReadResult>& out,
			size_t maxCount = std::numeric_limits<size_t>::max(),
			uint64_t maxBytes = std::numeric_limits<uint64_t>::max());

		bool TakePrefetched(const std::string& resolvedPath, std::vector<unsigned char>& out);

		void Pump(size_t maxInlineJobs = 4, uint64_t maxInlineBytes = 16ull * 1024 * 1024);
		void Flush();

		size_t PendingCount();
		Stats GetStats();

	private:

		struct CacheEntry
		{
			std::vector<unsigned char> bytes;
			uint64_t sequence = 0;
		};

		void WorkerMain();
		void ExecuteJob(AssetBackendSession& session);
		void PumpCallbacks();
		bool Matches(const ReadRequest& a, const ReadRequest& b) const;
		void CancelMatching(uint64_t key, uint64_t generation, bool matchKey);
		void StoreCached(ReadRequest& request, std::vector<unsigned char>& bytes);

		SessionFactory m_SessionFactory;
		Limits m_Limits;

		mutable std::mutex m_Mutex;
		std::condition_variable m_QueueCv;
		std::condition_variable m_StateCv;
		std::deque<ReadRequest> m_Queue;
		std::optional<ReadRequest> m_Active;
		std::deque<ReadResult> m_Completed;
		uint64_t m_PendingBytes = 0;
		uint64_t m_NextSequence = 1;
		uint64_t m_DuplicateRequests = 0;
		uint64_t m_CancelledRequests = 0;
		uint64_t m_RejectedRequests = 0;
		bool m_Stop = false;
		bool m_Initialized = false;
		Mode m_Mode = Mode::Worker;

		std::mutex m_CacheMutex;
		std::unordered_map<std::string, CacheEntry> m_Cache;
		uint64_t m_CacheBytes = 0;

		std::thread m_Worker;
		std::unique_ptr<AssetBackendSession> m_InlineSession;
	};
}

#endif // _FURY_ASSET_LOADER_H_
