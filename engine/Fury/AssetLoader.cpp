#include "AssetLoader.h"

#include <algorithm>

#include "Fury/AssetBackend.h"
#include "Fury/Profiler.h"
#include "Fury/TexturePayload.h"
#include "Fury/MeshStreamPayload.h"

namespace fury
{
	AssetLoader::AssetLoader()
		: m_SessionFactory([]() { return AssetBackend::CreateSession(); })
	{
	}

	AssetLoader::AssetLoader(SessionFactory sessionFactory)
		: m_SessionFactory(std::move(sessionFactory))
	{
	}

	AssetLoader::~AssetLoader()
	{
		Shutdown();
	}

	AssetLoader& AssetLoader::Get()
	{
		static AssetLoader instance;
		return instance;
	}

	void AssetLoader::Initialize(int workers)
	{
		Initialize(m_Limits, workers == 0 ? Mode::Inline : Mode::Worker);
	}

	void AssetLoader::Initialize(const Limits& limits, Mode mode)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (m_Initialized)
			return;
		m_Limits = limits;
		m_Mode = mode;
		m_Stop = false;
		m_Initialized = true;
		if (m_Mode == Mode::Worker)
			m_Worker = std::thread([this]() { WorkerMain(); });
	}

	void AssetLoader::Shutdown()
	{
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Stop = true;
			m_Initialized = false;
			m_Queue.clear();
		}
		m_QueueCv.notify_all();
		if (m_Worker.joinable())
			m_Worker.join();

		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Queue.clear();
			m_Active.reset();
			m_Completed.clear();
			m_PendingBytes = 0;
			m_InlineSession.reset();
		}
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		m_Cache.clear();
		m_CacheBytes = 0;
	}

	bool AssetLoader::IsUp() const
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		return m_Initialized && !m_Stop;
	}

	AssetLoader::Mode AssetLoader::GetMode() const
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		return m_Mode;
	}

	void AssetLoader::Submit(const std::string& resolvedPath, int priority, DoneCallback cb)
	{
		ReadRequest request;
		request.path = resolvedPath;
		request.priority = priority;
		request.cacheResult = true;
		request.callback = std::move(cb);
		SubmitRead(std::move(request));
	}

	void AssetLoader::Prefetch(const std::string& resolvedPath, int priority)
	{
		{
			std::lock_guard<std::mutex> lock(m_CacheMutex);
			if (m_Cache.find(resolvedPath) != m_Cache.end())
				return;
		}
		Submit(resolvedPath, priority, {});
	}

	bool AssetLoader::SubmitRead(ReadRequest request)
	{
		if (request.path.empty() || request.size == 0 ||
			(request.size != WholeAsset && request.size > std::numeric_limits<size_t>::max()))
			return false;
		if (request.size != WholeAsset && request.offset > std::numeric_limits<uint64_t>::max() - request.size)
			return false;

		if (request.estimatedBytes == 0 && request.size != WholeAsset)
			request.estimatedBytes = request.size;
		if (request.estimatedBytes == 0)
		{
			uint64_t size = 0;
			if (AssetBackend::AssetSize(request.path, size, request.packed))
				request.estimatedBytes = size;
		}

		std::lock_guard<std::mutex> lock(m_Mutex);
		if (!m_Initialized || m_Stop)
			return false;

		auto duplicate = [&](const ReadRequest& other)
		{
			return !other.cancelRequested && Matches(request, other);
		};
		if (std::any_of(m_Queue.begin(), m_Queue.end(), duplicate) ||
			(m_Active && duplicate(*m_Active)))
		{
			++m_DuplicateRequests;
			return false;
		}
		for (const ReadResult& result : m_Completed)
		{
			if (!result.cancelled && duplicate(result.request))
			{
				++m_DuplicateRequests;
				return false;
			}
		}

		if (request.estimatedBytes == 0)
			request.estimatedBytes = m_Limits.maxPendingBytes;
		if (m_Queue.size() + (m_Active ? 1 : 0) + m_Completed.size() >= m_Limits.maxRequests ||
			request.estimatedBytes > m_Limits.maxPendingBytes ||
			m_PendingBytes > m_Limits.maxPendingBytes - request.estimatedBytes)
		{
			++m_RejectedRequests;
			return false;
		}

		request.sequence = m_NextSequence++;
		m_PendingBytes += request.estimatedBytes;
		m_Queue.push_back(std::move(request));
		m_QueueCv.notify_one();
		return true;
	}

	bool AssetLoader::Matches(const ReadRequest& a, const ReadRequest& b) const
	{
		return a.path == b.path && a.offset == b.offset && a.size == b.size &&
			a.key == b.key && a.generation == b.generation && a.detail == b.detail && a.packed == b.packed &&
			a.payloadKind == b.payloadKind && a.srgb == b.srgb && a.generateMips == b.generateMips;
	}

	void AssetLoader::Cancel(uint64_t key, uint64_t generation)
	{
		CancelMatching(key, generation, true);
	}

	void AssetLoader::CancelGeneration(uint64_t generation)
	{
		CancelMatching(0, generation, false);
	}

	void AssetLoader::CancelMatching(uint64_t key, uint64_t generation, bool matchKey)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		auto matches = [&](const ReadRequest& request)
		{
			return request.generation == generation && (!matchKey || request.key == key);
		};
		for (auto it = m_Queue.begin(); it != m_Queue.end();)
		{
			if (!matches(*it))
			{
				++it;
				continue;
			}
			ReadResult result;
			result.request = std::move(*it);
			m_PendingBytes -= result.request.estimatedBytes;
			result.cancelled = true;
			result.request.cancelRequested = true;
			result.error = "cancelled";
			m_Completed.push_back(std::move(result));
			it = m_Queue.erase(it);
			++m_CancelledRequests;
		}
		if (m_Active && matches(*m_Active) && !m_Active->cancelRequested)
		{
			m_Active->cancelRequested = true;
			++m_CancelledRequests;
		}
		for (ReadResult& result : m_Completed)
		{
			if (result.cancelled || !matches(result.request))
				continue;
			m_PendingBytes -= result.stagingBytes;
			result.bytes.clear();
			result.texturePayload.reset();
			result.meshPayload.reset();
			result.stagingBytes = 0;
			result.cancelled = true;
			result.request.cancelRequested = true;
			result.error = "cancelled";
			++m_CancelledRequests;
		}
	}

	size_t AssetLoader::TakeResults(std::vector<ReadResult>& out, size_t maxCount, uint64_t maxBytes)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		size_t count = 0;
		uint64_t bytes = 0;
		while (count < maxCount)
		{
			auto best = m_Completed.end();
			for (auto it = m_Completed.begin(); it != m_Completed.end(); ++it)
			{
				if (it->request.cacheResult || it->request.callback)
					continue;
				if (best == m_Completed.end() || it->request.priority > best->request.priority ||
					(it->request.priority == best->request.priority && it->request.sequence < best->request.sequence))
					best = it;
			}
			if (best == m_Completed.end())
				break;
			if (count > 0 && best->stagingBytes > maxBytes - std::min(maxBytes, bytes))
				break;
			bytes += best->stagingBytes;
			m_PendingBytes -= best->stagingBytes;
			out.push_back(std::move(*best));
			m_Completed.erase(best);
			++count;
		}
		return count;
	}

	bool AssetLoader::TakePrefetched(const std::string& resolvedPath, std::vector<unsigned char>& out)
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		auto it = m_Cache.find(resolvedPath);
		if (it == m_Cache.end())
			return false;
		out = std::move(it->second.bytes);
		m_CacheBytes -= out.size();
		m_Cache.erase(it);
		return true;
	}

	void AssetLoader::StoreCached(ReadRequest& request, std::vector<unsigned char>& bytes)
	{
		if (!request.cacheResult || bytes.empty())
			return;
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		auto existing = m_Cache.find(request.path);
		if (existing != m_Cache.end())
		{
			m_CacheBytes -= existing->second.bytes.size();
			m_Cache.erase(existing);
		}
		while (!m_Cache.empty() && bytes.size() <= m_Limits.maxCacheBytes &&
			m_CacheBytes > m_Limits.maxCacheBytes - bytes.size())
		{
			auto oldest = std::min_element(m_Cache.begin(), m_Cache.end(), [](const auto& a, const auto& b)
			{
				return a.second.sequence < b.second.sequence;
			});
			m_CacheBytes -= oldest->second.bytes.size();
			m_Cache.erase(oldest);
		}
		if (bytes.size() > m_Limits.maxCacheBytes ||
			m_CacheBytes > m_Limits.maxCacheBytes - bytes.size())
			return;
		m_CacheBytes += bytes.size();
		m_Cache.emplace(request.path, CacheEntry{ std::move(bytes), request.sequence });
	}

	void AssetLoader::Pump(size_t maxInlineJobs, uint64_t maxInlineBytes)
	{
		if (GetMode() == Mode::Inline && IsUp())
		{
			if (m_InlineSession == nullptr)
				m_InlineSession = m_SessionFactory();
			size_t jobs = 0;
			uint64_t bytes = 0;
			while (jobs < maxInlineJobs)
			{
				{
					std::lock_guard<std::mutex> lock(m_Mutex);
					if (m_Queue.empty() || m_Stop)
						break;
					auto best = std::max_element(m_Queue.begin(), m_Queue.end(), [](const ReadRequest& a, const ReadRequest& b)
					{
						if (a.priority != b.priority)
							return a.priority < b.priority;
						return a.sequence > b.sequence;
					});
					const uint64_t estimate = best->estimatedBytes;
					if (jobs > 0 && estimate > maxInlineBytes - std::min(maxInlineBytes, bytes))
						break;
					bytes += estimate;
					m_Active.emplace(std::move(*best));
					m_Queue.erase(best);
				}
				ExecuteJob(*m_InlineSession);
				++jobs;
			}
		}
		PumpCallbacks();
	}

	void AssetLoader::PumpCallbacks()
	{
		for (;;)
		{
			ReadResult result;
			{
				std::lock_guard<std::mutex> lock(m_Mutex);
				auto best = m_Completed.end();
				for (auto it = m_Completed.begin(); it != m_Completed.end(); ++it)
				{
					if (!it->request.cacheResult && !it->request.callback)
						continue;
					if (best == m_Completed.end() || it->request.priority > best->request.priority ||
						(it->request.priority == best->request.priority && it->request.sequence < best->request.sequence))
						best = it;
				}
				if (best == m_Completed.end())
					return;
				m_PendingBytes -= best->stagingBytes;
				result = std::move(*best);
				m_Completed.erase(best);
			}
			bool ok = result.Succeeded();
			if (ok)
				StoreCached(result.request, result.bytes);
			if (result.request.callback)
				result.request.callback(result.request.path, ok);
		}
	}

	void AssetLoader::Flush()
	{
		FURY_ZONE;
		for (;;)
		{
			Pump(std::numeric_limits<size_t>::max(), std::numeric_limits<uint64_t>::max());
			std::unique_lock<std::mutex> lock(m_Mutex);
			if (m_Queue.empty() && !m_Active)
				break;
			if (m_Mode == Mode::Inline)
				continue;
			m_StateCv.wait(lock, [&] { return m_Queue.empty() && !m_Active; });
		}
		PumpCallbacks();
	}

	size_t AssetLoader::PendingCount()
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		return m_Queue.size() + (m_Active ? 1 : 0) + m_Completed.size();
	}

	AssetLoader::Stats AssetLoader::GetStats()
	{
		Stats stats;
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			stats.queuedRequests = m_Queue.size();
			stats.activeRequests = m_Active ? 1 : 0;
			stats.completedRequests = m_Completed.size();
			stats.pendingRequests = stats.queuedRequests + stats.activeRequests + stats.completedRequests;
			stats.pendingBytes = m_PendingBytes;
			stats.duplicateRequests = m_DuplicateRequests;
			stats.cancelledRequests = m_CancelledRequests;
			stats.rejectedRequests = m_RejectedRequests;
		}
		{
			std::lock_guard<std::mutex> lock(m_CacheMutex);
			stats.cachedBytes = m_CacheBytes;
		}
		return stats;
	}

	void AssetLoader::ExecuteJob(AssetBackendSession& session)
	{
		std::vector<unsigned char> bytes;
		std::string error;
		uint64_t stagingBytes = 0;
		std::shared_ptr<const TexturePayload> texturePayload;
		std::shared_ptr<const MeshStreamLodData> meshPayload;
		{
			FURY_ZONE_NAMED("AsyncLoading.Read");
			const ReadRequest& request = *m_Active;
			bool ok = false;
			if (request.size == WholeAsset)
			{
				ok = request.packed
					? session.ReadPackedBytes(request.path, bytes, error)
					: session.ReadAssetBytes(request.path, bytes, error);
			}
			else
			{
				ok = request.packed
					? session.ReadPackedRange(request.path, request.offset, (size_t)request.size, bytes, error)
					: session.ReadAssetRange(request.path, request.offset, (size_t)request.size, bytes, error);
			}
			stagingBytes = bytes.size();
			if (ok && request.payloadKind == AssetPayloadKind::DecodedTexture)
			{
				TexturePayload payload = DecodeTexturePayload(bytes, request.srgb, request.generateMips);
				if (!payload.Valid())
				{
					ok = false;
					error = payload.error;
				}
				else
				{
					for (const auto& level : payload.levels)
						stagingBytes += level.bytes.size();
					texturePayload = std::make_shared<const TexturePayload>(std::move(payload));
				}
			}
			if (ok && request.payloadKind == AssetPayloadKind::MeshLod)
			{
				MeshStreamDescriptor descriptor;
				descriptor.lods.resize(1);
				MeshStreamLodDescriptor& level = descriptor.lods[0];
				level.storedSize = bytes.size();
				level.rawSize = request.uncompressedSize;
				level.codec = request.codec;
				level.vertexLayout = request.vertexLayout;
				level.vertexCount = request.vertexCount;
				level.indexCount = request.indexCount;
				level.sha1 = request.integrity;
				MeshStreamReadResult payload = ReadMeshStreamLod(descriptor, 0, bytes.data(), bytes.size());
				if (!payload.Valid())
				{
					ok = false;
					error = payload.error;
				}
				else
				{
					meshPayload = std::make_shared<const MeshStreamLodData>(std::move(payload.data));
					stagingBytes = request.uncompressedSize;
				}
			}
			if (!ok)
			{
				bytes.clear();
				texturePayload.reset();
				meshPayload.reset();
				stagingBytes = 0;
				if (error.empty())
					error = "asset read failed";
			}
		}

		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			ReadResult result;
			result.request = std::move(*m_Active);
			result.bytes = std::move(bytes);
			result.texturePayload = std::move(texturePayload);
			result.meshPayload = std::move(meshPayload);
			result.stagingBytes = stagingBytes;
			result.error = std::move(error);
			if (result.request.cancelRequested)
			{
				result.cancelled = true;
				result.error = "cancelled";
				result.bytes.clear();
				result.texturePayload.reset();
				result.meshPayload.reset();
				result.stagingBytes = 0;
			}
			m_PendingBytes -= result.request.estimatedBytes;
			m_PendingBytes += result.stagingBytes;
			m_Completed.push_back(std::move(result));
			m_Active.reset();
		}
	}

	void AssetLoader::WorkerMain()
	{
		FURY_SET_THREAD_NAME("AsyncLoading");
		std::unique_ptr<AssetBackendSession> session = m_SessionFactory();
		for (;;)
		{
			{
				std::unique_lock<std::mutex> lock(m_Mutex);
				m_QueueCv.wait(lock, [&] { return m_Stop || !m_Queue.empty(); });
				if (m_Stop)
					return;
				auto best = std::max_element(m_Queue.begin(), m_Queue.end(), [](const ReadRequest& a, const ReadRequest& b)
				{
					if (a.priority != b.priority)
						return a.priority < b.priority;
					return a.sequence > b.sequence;
				});
				m_Active.emplace(std::move(*best));
				m_Queue.erase(best);
			}

			ExecuteJob(*session);
			m_StateCv.notify_all();
		}
	}
}
