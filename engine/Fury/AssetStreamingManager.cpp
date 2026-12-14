#include "AssetStreamingManager.h"

#include <algorithm>
#include <cmath>

#include "Fury/Profiler.h"

namespace
{
	constexpr uint64_t kMiB = 1024ull * 1024;
}

namespace fury
{
	AssetStreamingManager::AssetStreamingManager(AssetLoader& loader)
		: m_Loader(loader), m_GameThread(std::this_thread::get_id())
	{
		m_UploadHandler = [this](AssetStreamUpload&& upload)
		{
			AssetStreamUploadAck ack;
			ack.registration = upload.registration;
			ack.detail = upload.detail;
			ack.error = "no streaming upload handler";
			AcknowledgeUpload(ack);
		};
	}

	AssetStreamingManager::~AssetStreamingManager()
	{
		Shutdown();
	}

	void AssetStreamingManager::Configure(const AssetStreamingConfig& config)
	{
		m_Config = config;
		m_ShuttingDown = false;
	}

	void AssetStreamingManager::SetUploadHandler(UploadHandler handler, WaitUploads wait)
	{
		m_UploadHandler = std::move(handler);
		m_WaitUploads = std::move(wait);
	}

	void AssetStreamingManager::SetResidencyHandlers(ReleaseResidencyHandler release, ReleaseAssetHandler releaseAsset)
	{
		m_ReleaseResidency = std::move(release);
		m_ReleaseAsset = std::move(releaseAsset);
	}

	std::string AssetStreamingManager::MakeKey(AssetStreamKind kind, const std::string& canonicalPath)
	{
		return std::string(kind == AssetStreamKind::Texture ? "texture:" : "mesh:") + canonicalPath;
	}

	AssetStreamRegistration AssetStreamingManager::RegisterAsset(AssetStreamDescriptor descriptor,
		const std::shared_ptr<void>& association)
	{
		if (descriptor.levels.empty() || descriptor.baseLevel >= descriptor.levels.size())
			return {};
		std::string key = MakeKey(descriptor.kind, descriptor.canonicalPath);
		if (m_Records.find(key) != m_Records.end())
			UnregisterAsset(key);

		Record record;
		record.descriptor = std::make_shared<const AssetStreamDescriptor>(std::move(descriptor));
		record.association = association;
		record.registration.key = key;
		record.registration.generation = m_NextGeneration++;
		record.desiredLevel = record.descriptor->baseLevel;
		size_t count = record.descriptor->levels.size();
		record.resident.resize(count, false);
		record.readPending.resize(count, false);
		record.uploadQueued.resize(count, false);
		record.uploadPending.resize(count, false);
		record.requestKeys.resize(count, 0);
		record.reserved.resize(count, 0);
		record.cpuBytes.resize(count, 0);
		record.rhiBytes.resize(count, 0);
		record.uploadBytes.resize(count, 0);
		record.residentSince.resize(count, 0.0f);
		AssetStreamRegistration registration = record.registration;
		m_GenerationKeys[registration.generation] = key;
		m_Records.emplace(key, std::move(record));
		return registration;
	}

	void AssetStreamingManager::UnregisterAsset(const std::string& key)
	{
		auto it = m_Records.find(key);
		if (it == m_Records.end())
			return;
		Record& record = it->second;
		m_Loader.CancelGeneration(record.registration.generation);
		size_t kind = KindIndex(record.descriptor->kind);
		for (auto upload = m_UploadQueue.begin(); upload != m_UploadQueue.end();)
		{
			if (upload->record != &record)
			{
				++upload;
				continue;
			}
			m_QueuedUploadBytes -= record.uploadBytes[upload->detail];
			upload = m_UploadQueue.erase(upload);
		}
		for (size_t level = 0; level < record.descriptor->levels.size(); ++level)
		{
			if (record.readPending[level])
				++m_Counters.cancellations;
			ReleaseReservation(record, (uint32_t)level);
			if (record.uploadPending[level])
			{
				m_OutstandingUploadBytes -= record.uploadBytes[level];
				--m_OutstandingUploads;
			}
			if (record.resident[level])
			{
				uint64_t committed = record.cpuBytes[level] + record.rhiBytes[level];
				m_Committed[kind] -= committed;
				m_CommittedCpu[kind] -= record.cpuBytes[level];
				m_CommittedRhi[kind] -= record.rhiBytes[level];
				if (level >= record.descriptor->baseLevel)
					m_BaseCommitted[kind] -= committed;
				if (record.rhiBytes[level] > 0)
					m_DeferredReleases.push_back({ key, record.registration.generation,
						(uint32_t)level, m_Frame + 1 });
			}
		}
		m_GenerationKeys.erase(record.registration.generation);
		m_Records.erase(it);
		if (m_ReleaseAsset)
			m_ReleaseAsset(key);
	}

	AssetStreamingManager::Record* AssetStreamingManager::Find(const AssetStreamRegistration& registration)
	{
		auto it = m_Records.find(registration.key);
		if (it == m_Records.end() || it->second.registration.generation != registration.generation)
			return nullptr;
		return &it->second;
	}

	AssetStreamingManager::Record* AssetStreamingManager::FindGeneration(uint64_t generation)
	{
		auto generationIt = m_GenerationKeys.find(generation);
		if (generationIt == m_GenerationKeys.end())
			return nullptr;
		auto it = m_Records.find(generationIt->second);
		return it == m_Records.end() ? nullptr : &it->second;
	}

	const AssetStreamingManager::Record* AssetStreamingManager::FindGeneration(uint64_t generation) const
	{
		auto generationIt = m_GenerationKeys.find(generation);
		if (generationIt == m_GenerationKeys.end())
			return nullptr;
		auto it = m_Records.find(generationIt->second);
		return it == m_Records.end() ? nullptr : &it->second;
	}

	void AssetStreamingManager::RecordDemand(const AssetStreamRegistration& registration, uint32_t desiredLevel,
		float coverage, bool visible, uint64_t frame, float time)
	{
		if (m_Flushing || m_ShuttingDown)
			return;
		Record* record = Find(registration);
		if (!record)
			return;
		m_Time = time;
		m_Frame = std::max(m_Frame, frame);
		record->desiredLevel = m_ForceFullDetail ? 0 : std::min(desiredLevel, record->descriptor->baseLevel);
		record->visible = visible;
		if (visible)
		{
			record->lastUsedFrame = frame;
			record->lastVisibleFrame = frame;
			record->lastVisibleTime = time;
		}
		bool resident = record->desiredLevel < record->resident.size() && record->resident[record->desiredLevel];
		record->demand = visible ? std::min(1.0f, std::max(0.0f, coverage) + (resident ? 0.0f : 0.15f)) : 0.0f;
		for (uint32_t level = 0; level < record->desiredLevel && level < record->descriptor->baseLevel; ++level)
		{
			if (!record->readPending[level] || record->requestKeys[level] == 0)
				continue;
			m_Loader.Cancel(record->requestKeys[level], record->registration.generation);
			record->requestKeys[level] = 0;
			++m_Counters.cancellations;
		}
		UpdateState(*record);
	}

	bool AssetStreamingManager::PoolMatches(AssetStreamKind recordKind, AssetStreamKind pool) const
	{
		return !m_Config.separate_pools || recordKind == pool;
	}

	bool AssetStreamingManager::EnsureCapacity(Record& record, uint32_t detail, bool mandatory)
	{
		const AssetStreamLevel& level = record.descriptor->levels[detail];
		uint64_t cost = level.cpuBytes + level.rhiBytes;
		if (cost == 0)
			cost = level.sourceSize;
		AssetStreamKind poolKind = record.descriptor->kind;
		auto used = [&]
		{
			if (m_Config.separate_pools)
			{
				size_t index = KindIndex(poolKind);
				return m_Committed[index] + m_Reserved[index];
			}
			return m_Committed[0] + m_Committed[1] + m_Reserved[0] + m_Reserved[1];
		};
		uint64_t budget = m_Config.PoolBytes(poolKind == AssetStreamKind::Texture);
		while (used() > budget || cost > budget - std::min(budget, used()))
		{
			if (!EvictOne(poolKind, mandatory ? 2.0f : record.demand, mandatory, &record))
				break;
		}
		if (mandatory)
			return true;
		if (used() > budget || cost > budget - std::min(budget, used()))
			return false;
		if (m_Config.separate_pools)
			return m_BaseCommitted[KindIndex(poolKind)] <= budget;
		return m_BaseCommitted[0] + m_BaseCommitted[1] <= budget;
	}

	bool AssetStreamingManager::ScheduleLevel(Record& record, uint32_t detail, bool mandatory)
	{
		if (!m_Config.enabled || m_ShuttingDown || detail >= record.descriptor->levels.size() ||
			record.resident[detail] || record.readPending[detail] || record.uploadQueued[detail] ||
			record.uploadPending[detail] || m_Time < record.nextRetryTime)
			return false;
		if (!EnsureCapacity(record, detail, mandatory))
			return false;

		const AssetStreamLevel& level = record.descriptor->levels[detail];
		if (level.sourceSize == 0)
			return false;
		uint64_t reservation = level.cpuBytes + level.rhiBytes;
		if (reservation == 0)
			reservation = level.sourceSize;
		uint64_t requestKey = m_NextRequestKey++;
		AssetLoader::ReadRequest request;
		request.path = record.descriptor->canonicalPath;
		request.offset = level.sourceOffset;
		request.size = level.sourceSize;
		request.key = requestKey;
		request.generation = record.registration.generation;
		request.detail = detail;
		request.estimatedBytes = level.sourceSize;
		request.packed = record.descriptor->packed;
		request.payloadKind = record.descriptor->streamMesh ? AssetPayloadKind::MeshLod :
			(record.descriptor->decodedTexture ? AssetPayloadKind::DecodedTexture : AssetPayloadKind::Bytes);
		request.srgb = record.descriptor->srgb;
		request.generateMips = record.descriptor->generateMips;
		request.uncompressedSize = level.uncompressedSize;
		request.codec = level.codec;
		request.vertexLayout = level.vertexLayout;
		request.vertexCount = level.vertexCount;
		request.indexCount = level.indexCount;
		request.integrity = level.integrity;
		request.priority = mandatory ? 2000 : std::max(0, std::min(1000, (int)std::lround(record.demand * 1000.0f)));
		if (!m_Loader.SubmitRead(std::move(request)))
			return false;
		record.readPending[detail] = true;
		record.requestKeys[detail] = requestKey;
		record.reserved[detail] = reservation;
		m_Reserved[KindIndex(record.descriptor->kind)] += reservation;
		++m_OutstandingReads;
		++m_Counters.requests;
		return true;
	}

	void AssetStreamingManager::ScheduleRecord(Record& record)
	{
		if (record.descriptor->pinned)
		{
			for (size_t level = 0; level < record.descriptor->levels.size(); ++level)
				ScheduleLevel(record, (uint32_t)level, true);
			return;
		}
		for (size_t level = record.descriptor->baseLevel; level < record.descriptor->levels.size(); ++level)
			ScheduleLevel(record, (uint32_t)level, true);
		if (m_ForceFullDetail)
			record.desiredLevel = 0;
		bool promote = m_ForceFullDetail || (record.visible && record.demand >= m_Config.promote_threshold);
		if (!promote || record.desiredLevel >= record.descriptor->baseLevel)
			return;

		if (record.descriptor->kind == AssetStreamKind::Texture)
		{
			for (size_t level = 0; level < record.descriptor->baseLevel; ++level)
				if (record.readPending[level] || record.uploadQueued[level] || record.uploadPending[level])
					return;
			uint32_t frontier = record.descriptor->baseLevel;
			for (size_t level = 0; level < record.descriptor->baseLevel; ++level)
				if (record.resident[level])
					frontier = std::min(frontier, (uint32_t)level);
			if (frontier > record.desiredLevel)
				ScheduleLevel(record, frontier - 1, false);
		}
		else
			ScheduleLevel(record, record.desiredLevel, false);
	}

	void AssetStreamingManager::ReleaseReservation(Record& record, uint32_t detail)
	{
		if (record.reserved[detail] == 0)
			return;
		m_Reserved[KindIndex(record.descriptor->kind)] -= record.reserved[detail];
		record.reserved[detail] = 0;
	}

	float AssetStreamingManager::FailureBackoff(const Record& record) const
	{
		uint64_t shift = std::min<uint64_t>(record.failures, 6);
		return 0.25f * (float)(1ull << shift);
	}

	void AssetStreamingManager::ApplyResult(AssetLoader::ReadResult&& result)
	{
		if (m_OutstandingReads > 0)
			--m_OutstandingReads;
		++m_Counters.completions;
		Record* record = FindGeneration(result.request.generation);
		uint32_t detail = (uint32_t)result.request.detail;
		if (!record || detail >= record->descriptor->levels.size() || !record->readPending[detail])
		{
			++m_Counters.staleResults;
			return;
		}
		record->readPending[detail] = false;
		record->requestKeys[detail] = 0;
		if (result.cancelled)
		{
			ReleaseReservation(*record, detail);
			UpdateState(*record);
			return;
		}
		if (!result.Succeeded() || result.bytes.size() != record->descriptor->levels[detail].sourceSize)
		{
			ReleaseReservation(*record, detail);
			++record->failures;
			++m_Counters.failures;
			record->nextRetryTime = m_Time + FailureBackoff(*record);
			record->lastError = result.Succeeded() ? "streamed payload size mismatch" : result.error;
			UpdateState(*record);
			return;
		}

		QueuedUpload upload;
		upload.record = record;
		upload.detail = detail;
		upload.priority = result.request.priority;
		upload.sequence = m_NextUploadSequence++;
		upload.bytes = std::move(result.bytes);
		upload.texturePayload = std::move(result.texturePayload);
		upload.meshPayload = std::move(result.meshPayload);
		m_QueuedUploadBytes += result.stagingBytes;
		record->uploadQueued[detail] = true;
		record->uploadBytes[detail] = result.stagingBytes;
		m_UploadQueue.push_back(std::move(upload));
		UpdateState(*record);
	}

	void AssetStreamingManager::AcknowledgeUpload(const AssetStreamUploadAck& ack)
	{
		if (!m_ShuttingDown)
			m_Acks.push_back(ack);
	}

	void AssetStreamingManager::ApplyAck(const AssetStreamUploadAck& ack)
	{
		Record* record = Find(ack.registration);
		if (!record || ack.detail >= record->descriptor->levels.size() || !record->uploadPending[ack.detail])
		{
			++m_Counters.staleResults;
			return;
		}
		uint32_t detail = ack.detail;
		record->uploadPending[detail] = false;
		m_OutstandingUploadBytes -= record->uploadBytes[detail];
		--m_OutstandingUploads;
		record->uploadBytes[detail] = 0;
		ReleaseReservation(*record, detail);
		if (!ack.success)
		{
			++record->failures;
			++m_Counters.failures;
			++m_Counters.uploadFailures;
			record->nextRetryTime = m_Time + FailureBackoff(*record);
			record->lastError = ack.error.empty() ? "stream upload failed" : ack.error;
			UpdateState(*record);
			return;
		}

		size_t kind = KindIndex(record->descriptor->kind);
		uint64_t rhiBytes = ack.actualRhiBytes == 0 ? record->descriptor->levels[detail].rhiBytes : ack.actualRhiBytes;
		uint64_t cpuBytes = record->descriptor->levels[detail].cpuBytes;
		record->resident[detail] = true;
		if (detail < record->descriptor->baseLevel)
			record->evicted = false;
		record->cpuBytes[detail] = cpuBytes;
		record->rhiBytes[detail] = rhiBytes;
		record->residentSince[detail] = m_Time;
		record->lastError.clear();
		m_Committed[kind] += cpuBytes + rhiBytes;
		m_CommittedCpu[kind] += cpuBytes;
		m_CommittedRhi[kind] += rhiBytes;
		if (detail >= record->descriptor->baseLevel)
			m_BaseCommitted[kind] += cpuBytes + rhiBytes;
		m_Peak[kind] = std::max(m_Peak[kind], m_Committed[kind]);
		m_PeakShared = std::max(m_PeakShared, m_Committed[0] + m_Committed[1]);
		if (detail < record->descriptor->baseLevel)
			++m_Counters.promotions;
		UpdateState(*record);
	}

	void AssetStreamingManager::SubmitUploads()
	{
		if (!m_UploadHandler)
			return;
		FURY_ZONE_NAMED("Streaming.Upload");
		size_t submitted = 0;
		uint64_t submittedBytes = 0;
		uint64_t byteLimit = m_Config.upload_mib * kMiB;
		while (!m_UploadQueue.empty() && submitted < m_Config.upload_requests)
		{
			auto best = m_UploadQueue.end();
			for (auto it = m_UploadQueue.begin(); it != m_UploadQueue.end(); ++it)
			{
				if (best == m_UploadQueue.end() || it->priority > best->priority ||
					(it->priority == best->priority && it->sequence < best->sequence))
					best = it;
			}
			uint64_t bytes = best->record->uploadBytes[best->detail];
			if (m_OutstandingUploads >= m_Config.queue_requests)
				break;
			if (m_OutstandingUploads > 0 &&
				(m_OutstandingUploadBytes > byteLimit || bytes > byteLimit - m_OutstandingUploadBytes))
				break;
			if (submittedBytes > byteLimit || (submitted > 0 && bytes > byteLimit - submittedBytes))
				break;

			Record* record = best->record;
			uint32_t detail = best->detail;
			AssetStreamUpload upload;
			upload.descriptor = record->descriptor;
			upload.registration = record->registration;
			upload.detail = detail;
			upload.bytes = std::move(best->bytes);
			upload.texturePayload = std::move(best->texturePayload);
			upload.meshPayload = std::move(best->meshPayload);
			m_QueuedUploadBytes -= bytes;
			m_UploadQueue.erase(best);
			record->uploadQueued[detail] = false;
			record->uploadPending[detail] = true;
			m_OutstandingUploadBytes += bytes;
			++m_OutstandingUploads;
			++submitted;
			submittedBytes += bytes;
			m_UploadHandler(std::move(upload));
		}
	}

	void AssetStreamingManager::Pump(float time)
	{
		if (m_ShuttingDown || std::this_thread::get_id() != m_GameThread)
			return;
		FURY_ZONE_NAMED("Streaming.Integrate");
		m_Time = time;
		std::vector<AssetStreamUploadAck> acks;
		acks.swap(m_Acks);
		for (const auto& ack : acks)
			ApplyAck(ack);

		uint64_t uploadLimit = m_Config.upload_mib * kMiB;
		uint64_t uploadUsed = m_QueuedUploadBytes + m_OutstandingUploadBytes;
		if (uploadUsed < uploadLimit)
		{
			uint64_t allowance = std::min(m_Config.completion_mib * kMiB, uploadLimit - uploadUsed);
			std::vector<AssetLoader::ReadResult> results;
			m_Loader.TakeResults(results, m_Config.completion_requests, allowance);
			for (auto& result : results)
				ApplyResult(std::move(result));
		}
		SubmitUploads();
		if (!m_Flushing)
			for (auto& [key, record] : m_Records)
			{
				if (record.visible && record.lastVisibleFrame < m_Frame)
				{
					record.visible = false;
					record.demand = 0.0f;
				}
			}
		if (!m_Paused && m_Config.enabled)
			for (auto& [key, record] : m_Records)
			{
				ScheduleRecord(record);
				UpdateState(record);
			}
		RetireFrames();
	}

	bool AssetStreamingManager::EvictOne(AssetStreamKind pool, float incomingDemand, bool mandatory, const Record* incoming)
	{
		Record* best = nullptr;
		uint32_t bestDetail = 0;
		for (auto& [key, record] : m_Records)
		{
			if (&record == incoming || !PoolMatches(record.descriptor->kind, pool) || record.descriptor->pinned)
				continue;
			if (record.descriptor->kind == AssetStreamKind::Texture)
			{
				bool promoting = false;
				for (uint32_t level = 0; level < record.descriptor->baseLevel; ++level)
					promoting = promoting || record.readPending[level] || record.uploadQueued[level] || record.uploadPending[level];
				if (promoting)
					continue;
			}
			for (uint32_t level = 0; level < record.descriptor->baseLevel; ++level)
			{
				if (!record.resident[level] || m_Time < record.residentSince[level] + m_Config.dwell_seconds)
					continue;
				if (record.descriptor->kind == AssetStreamKind::Texture && level != ResidentFinest(record))
					continue;
				if (!record.visible && m_Time < record.lastVisibleTime + m_Config.hidden_grace_seconds)
					continue;
				if (record.visible && !mandatory)
				{
					if (record.demand >= incomingDemand)
						continue;
					if (record.demand >= m_Config.evict_threshold && record.demand + 0.05f >= incomingDemand)
						continue;
				}
				if (!best || record.demand < best->demand ||
					(record.demand == best->demand && record.lastUsedFrame < best->lastUsedFrame) ||
					(record.demand == best->demand && record.lastUsedFrame == best->lastUsedFrame && key < best->registration.key) ||
					(record.demand == best->demand && record.lastUsedFrame == best->lastUsedFrame &&
						key == best->registration.key && level > bestDetail))
				{
					best = &record;
					bestDetail = level;
				}
			}
		}
		if (!best)
			return false;
		EvictLevel(*best, bestDetail);
		return true;
	}

	void AssetStreamingManager::EvictLevel(Record& record, uint32_t detail)
	{
		if (!record.resident[detail] || detail >= record.descriptor->baseLevel)
			return;
		size_t kind = KindIndex(record.descriptor->kind);
		uint64_t committed = record.cpuBytes[detail] + record.rhiBytes[detail];
		m_Committed[kind] -= committed;
		m_CommittedCpu[kind] -= record.cpuBytes[detail];
		m_CommittedRhi[kind] -= record.rhiBytes[detail];
		if (record.rhiBytes[detail] > 0)
			m_DeferredReleases.push_back({ record.registration.key, record.registration.generation, detail, m_Frame + 1 });
		record.resident[detail] = false;
		record.cpuBytes[detail] = 0;
		record.rhiBytes[detail] = 0;
		record.residentSince[detail] = 0.0f;
		record.evicted = true;
		++m_Counters.evictions;
		UpdateState(record);
		if (m_ReleaseResidency)
			m_ReleaseResidency(record.registration, detail);
	}

	uint32_t AssetStreamingManager::ResidentFinest(const Record& record) const
	{
		for (size_t level = 0; level < record.resident.size(); ++level)
			if (record.resident[level])
				return (uint32_t)level;
		return record.descriptor->baseLevel;
	}

	bool AssetStreamingManager::BaseReady(const Record& record) const
	{
		for (size_t level = record.descriptor->baseLevel; level < record.resident.size(); ++level)
			if (!record.resident[level])
				return false;
		return true;
	}

	bool AssetStreamingManager::Pending(const Record& record) const
	{
		for (size_t level = 0; level < record.resident.size(); ++level)
			if (record.readPending[level] || record.uploadQueued[level] || record.uploadPending[level])
				return true;
		return false;
	}

	void AssetStreamingManager::UpdateState(Record& record)
	{
		if (!BaseReady(record))
			record.state = Pending(record) ? AssetResidencyState::LoadingBase :
				(!record.lastError.empty() ? AssetResidencyState::Failed : AssetResidencyState::Empty);
		else if (Pending(record))
			record.state = AssetResidencyState::LoadingDetail;
		else if (record.desiredLevel < record.resident.size() && record.resident[record.desiredLevel])
			record.state = AssetResidencyState::Ready;
		else if (!record.lastError.empty())
			record.state = AssetResidencyState::Failed;
		else
			record.state = record.evicted ? AssetResidencyState::Evicted : AssetResidencyState::BaseReady;
	}

	void AssetStreamingManager::CompleteFrame(uint64_t frame)
	{
		m_Frame = std::max(m_Frame, frame);
		RetireFrames();
	}

	bool AssetStreamingManager::ReleaseResidency(const AssetStreamRegistration& registration, uint32_t detail)
	{
		Record* record = Find(registration);
		if (!record || detail >= record->descriptor->baseLevel || !record->resident[detail])
			return false;
		EvictLevel(*record, detail);
		return true;
	}

	void AssetStreamingManager::RetireFrames()
	{
		while (!m_DeferredReleases.empty() && m_DeferredReleases.front().readyFrame <= m_Frame)
		{
			m_DeferredReleases.pop_front();
			++m_Counters.deferredReleases;
		}
	}

	void AssetStreamingManager::ApplyConfiguration(const AssetStreamingConfig& config)
	{
		ResizePools(config.separate_pools, config.pool_mib, config.texture_pool_mib, config.mesh_pool_mib);
		m_Config = config;
	}

	void AssetStreamingManager::ResizePools(bool separate, uint64_t sharedMiB, uint64_t textureMiB, uint64_t meshMiB)
	{
		m_Config.separate_pools = separate;
		m_Config.pool_mib = sharedMiB;
		m_Config.texture_pool_mib = textureMiB;
		m_Config.mesh_pool_mib = meshMiB;
		for (int i = 0; i < (separate ? 2 : 1); ++i)
		{
			AssetStreamKind kind = i == 0 ? AssetStreamKind::Texture : AssetStreamKind::Mesh;
			size_t index = KindIndex(kind);
			uint64_t budget = m_Config.PoolBytes(i == 0);
			auto committed = [&]
			{
				return separate ? m_Committed[index] : m_Committed[0] + m_Committed[1];
			};
			while (committed() > budget && EvictOne(kind, 2.0f, true))
			{
			}
		}
	}

	AssetResidency AssetStreamingManager::Residency(const std::string& key) const
	{
		auto it = m_Records.find(key);
		if (it == m_Records.end())
			return {};
		const Record& record = it->second;
		AssetResidency out;
		out.generation = record.registration.generation;
		out.desiredLevel = record.desiredLevel;
		out.residentFinest = ResidentFinest(record);
		out.lastVisibleFrame = record.lastVisibleFrame;
		out.failures = record.failures;
		out.demand = record.demand;
		out.baseReady = BaseReady(record);
		out.pending = Pending(record);
		out.residentLevels = record.resident;
		out.lastError = record.lastError;
		out.state = record.state;
		for (size_t level = 0; level < record.resident.size(); ++level)
		{
			out.committedCpuBytes += record.cpuBytes[level];
			out.committedRhiBytes += record.rhiBytes[level];
		}
		return out;
	}

	AssetStreamPoolStats AssetStreamingManager::PoolStats(AssetStreamKind kind) const
	{
		AssetStreamPoolStats stats;
		stats.configuredBytes = m_Config.PoolBytes(kind == AssetStreamKind::Texture);
		size_t first = m_Config.separate_pools ? KindIndex(kind) : 0;
		size_t last = m_Config.separate_pools ? first + 1 : 2;
		for (size_t i = first; i < last; ++i)
		{
			stats.residentBytes += m_Committed[i];
			stats.residentCpuBytes += m_CommittedCpu[i];
			stats.residentRhiBytes += m_CommittedRhi[i];
			stats.baseBytes += m_BaseCommitted[i];
			stats.reservedBytes += m_Reserved[i];
			stats.peakBytes = m_Config.separate_pools ? m_Peak[i] : m_PeakShared;
		}
		AssetLoader::Stats loader = m_Loader.GetStats();
		stats.queuedReads = loader.queuedRequests + loader.activeRequests;
		stats.queuedReadBytes = loader.pendingBytes;
		for (const auto& [key, record] : m_Records)
		{
			if (!PoolMatches(record.descriptor->kind, kind))
				continue;
			for (size_t level = 0; level < record.resident.size(); ++level)
			{
				if (record.uploadQueued[level] || record.uploadPending[level])
				{
					++stats.queuedUploads;
					stats.queuedUploadBytes += record.uploadBytes[level];
				}
			}
		}
		stats.deferredReleases = m_DeferredReleases.size();
		stats.overBudget = stats.baseBytes > stats.configuredBytes ||
			stats.residentBytes + stats.reservedBytes > stats.configuredBytes;
		return stats;
	}

	bool AssetStreamingManager::ReconcileAccounting() const
	{
		uint64_t committed[2] = {};
		uint64_t cpu[2] = {};
		uint64_t rhi[2] = {};
		uint64_t base[2] = {};
		uint64_t reserved[2] = {};
		for (const auto& [key, record] : m_Records)
		{
			size_t kind = KindIndex(record.descriptor->kind);
			for (size_t level = 0; level < record.resident.size(); ++level)
			{
				cpu[kind] += record.cpuBytes[level];
				rhi[kind] += record.rhiBytes[level];
				reserved[kind] += record.reserved[level];
				if (level >= record.descriptor->baseLevel)
					base[kind] += record.cpuBytes[level] + record.rhiBytes[level];
			}
		}
		committed[0] = cpu[0] + rhi[0];
		committed[1] = cpu[1] + rhi[1];
		for (size_t i = 0; i < 2; ++i)
			if (committed[i] != m_Committed[i] || cpu[i] != m_CommittedCpu[i] ||
				rhi[i] != m_CommittedRhi[i] || base[i] != m_BaseCommitted[i] || reserved[i] != m_Reserved[i])
				return false;
		return true;
	}

	bool AssetStreamingManager::IsIdle() const
	{
		if (m_OutstandingReads != 0 || !m_UploadQueue.empty() || !m_Acks.empty() ||
			!m_DeferredReleases.empty() || m_OutstandingUploads != 0)
			return false;
		for (const auto& [key, record] : m_Records)
			if (Pending(record))
				return false;
		return true;
	}

	void AssetStreamingManager::WaitForIdle()
	{
		if (std::this_thread::get_id() != m_GameThread || m_ShuttingDown)
			return;
		FURY_ZONE_NAMED("Streaming.Flush");
		for (;;)
		{
			AssetLoader::Stats loader = m_Loader.GetStats();
			if (loader.queuedRequests != 0 || loader.activeRequests != 0)
				m_Loader.Flush();
			if (m_WaitUploads)
				m_WaitUploads();
			Pump(m_Time);
			CompleteFrame(m_Frame + 1);
			if (IsIdle())
				return;
			std::this_thread::yield();
		}
	}

	void AssetStreamingManager::FlushStreaming(bool fullDetail)
	{
		bool previousForce = m_ForceFullDetail;
		bool previousPause = m_Paused;
		m_Flushing = true;
		m_Paused = false;
		m_ForceFullDetail = fullDetail || previousForce;
		if (m_ForceFullDetail)
			for (auto& [key, record] : m_Records)
				record.desiredLevel = 0;
		WaitForIdle();
		m_ForceFullDetail = previousForce;
		m_Paused = previousPause;
		m_Flushing = false;
	}

	void AssetStreamingManager::Shutdown()
	{
		if (m_ShuttingDown)
			return;
		m_ShuttingDown = true;
		for (const auto& [key, record] : m_Records)
			m_Loader.CancelGeneration(record.registration.generation);
		m_Loader.Shutdown();
		m_Records.clear();
		m_GenerationKeys.clear();
		m_UploadQueue.clear();
		m_Acks.clear();
		m_DeferredReleases.clear();
		m_UploadHandler = {};
		m_WaitUploads = {};
		for (size_t i = 0; i < 2; ++i)
		{
			m_Committed[i] = 0;
			m_CommittedCpu[i] = 0;
			m_CommittedRhi[i] = 0;
			m_BaseCommitted[i] = 0;
			m_Reserved[i] = 0;
		}
		m_QueuedUploadBytes = 0;
		m_OutstandingUploadBytes = 0;
		m_OutstandingUploads = 0;
		m_OutstandingReads = 0;
	}
}
