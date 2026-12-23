#include "AssetStreamingRuntime.h"

#include <algorithm>
#include <map>

#include "Fury/AssetBackend.h"
#include "Fury/FramePacket.h"
#include "Fury/Engine.h"
#include "Fury/Ktx2Loader.h"
#include "Fury/Mesh.h"
#include "Fury/MeshStreamPayloadStore.h"
#include "Fury/Profiler.h"
#include "Fury/Scene.h"
#include "Fury/RHI/RHIResources.h"
#include "Fury/RenderThread.h"
#include "Fury/StreamedRHIResources.h"
#include "Fury/Texture.h"
#include "Fury/TexturePayload.h"

namespace
{
	fury::AssetStreamingConfig s_Config;
	bool s_Enabled = false;
	bool s_Started = false;
	std::unique_ptr<fury::AssetStreamingManager> s_Manager;
	std::unique_ptr<fury::StreamedRHIUploadService> s_Uploads;
	std::map<std::string, std::weak_ptr<fury::Texture>> s_Textures;
	std::map<std::string, std::weak_ptr<fury::Mesh>> s_Meshes;
	std::map<std::string, std::pair<const void*, bool>> s_TextureStates;
	std::map<std::string, std::pair<const void*, bool>> s_MeshStates;
	struct TextureReactivation
	{
		std::weak_ptr<fury::Texture> texture;
		std::string filePath;
		bool srgb = false;
		bool mipMap = false;
		const void* scene = nullptr;
	};
	std::vector<TextureReactivation> s_ReactivationTextures;
	std::vector<std::pair<std::weak_ptr<fury::Mesh>, const void*>> s_ReactivationMeshes;
	thread_local const fury::FramePacket* s_ActiveFrame = nullptr;

	uint32_t ReadU32(const unsigned char* bytes)
	{
		return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
	}

	void SyncTextures()
	{
		if (!s_Manager || !s_Uploads)
			return;
		for (auto it = s_Textures.begin(); it != s_Textures.end();)
		{
			auto texture = it->second.lock();
			if (!texture)
			{
				s_Manager->UnregisterAsset(it->first);
				s_TextureStates.erase(it->first);
				it = s_Textures.erase(it);
				continue;
			}
			fury::AssetResidency residency = s_Manager->Residency(it->first);
			uint32_t finest = residency.residentFinest;
			auto generation = s_Uploads->Current(it->first, finest);
			auto& state = s_TextureStates[it->first];
			if (state.first != generation.get() || state.second != residency.baseReady)
			{
				state = { generation.get(), residency.baseReady };
				fury::RenderThread::Get().EnqueueJob([texture, generation, finest, baseReady = residency.baseReady]()
				{
					texture->UpdateStreamResidency(generation ? generation->texture : nullptr, finest, baseReady);
					if (generation && generation->texture)
					{
						const auto& desc = generation->texture->GetDesc();
						texture->UpdateStreamMetadata(desc.Format, desc.Width, desc.Height);
					}
				});
			}
			++it;
		}
	}
	void SyncMeshes()
	{
		if (!s_Manager || !s_Uploads)
			return;
		for (auto it = s_Meshes.begin(); it != s_Meshes.end();)
		{
			auto root = it->second.lock();
			if (!root)
			{
				s_Manager->UnregisterAsset(it->first);
				const std::string prefix = it->first + "#";
				for (auto state = s_MeshStates.lower_bound(prefix);
					state != s_MeshStates.end() && state->first.compare(0, prefix.size(), prefix) == 0;)
					state = s_MeshStates.erase(state);
				it = s_Meshes.erase(it);
				continue;
			}
			fury::AssetResidency residency = s_Manager->Residency(it->first);
			for (uint32_t lod = 0; lod < root->GetLodCount(); ++lod)
			{
				auto shell = root->GetLodMesh(lod);
				if (!shell)
					continue;
				bool resident = lod < residency.residentLevels.size() && residency.residentLevels[lod];
				auto generation = s_Uploads->Current(it->first, lod);
				std::string stateKey = it->first + "#" + std::to_string(lod);
				auto& state = s_MeshStates[stateKey];
				if (state.first != generation.get() || state.second != residency.baseReady)
				{
					state = { generation.get(), residency.baseReady };
					fury::RenderThread::Get().EnqueueJob([shell, generation, resident, baseReady = residency.baseReady]()
					{
						shell->UpdateStreamResidency(generation, resident, baseReady);
					});
				}
			}
			++it;
		}
	}
}

namespace fury
{
	std::string ResolveStreamAssetPath(const std::string& filePath)
	{
		const bool absolute = !filePath.empty() && (filePath.front() == '/' || filePath.front() == '\\' ||
			(filePath.size() >= 2 && filePath[1] == ':'));
		return absolute ? filePath : Scene::ResolveAsset(filePath);
	}

	void AssetStreamingRuntime::Configure(const AssetStreamingConfig& config)
	{
		if (!s_Textures.empty() || !s_Meshes.empty())
		{
			s_ReactivationTextures.clear();
			s_ReactivationMeshes.clear();
			for (const auto& [key, weak] : s_Textures)
			{
				auto texture = weak.lock();
				if (texture)
					s_ReactivationTextures.push_back({ texture, texture->GetPath(),
						texture->GetFormat() == TextureFormat::SRGB8_ALPHA8, texture->GetMipmap(), Scene::Active.get() });
			}
			for (const auto& [key, weak] : s_Meshes)
				if (auto mesh = weak.lock()) s_ReactivationMeshes.push_back({ mesh, Scene::Active.get() });
		}

		RenderThread::Get().Flush();
		std::vector<std::shared_ptr<Texture>> textures;
		for (const auto& [key, weak] : s_Textures)
			if (auto texture = weak.lock()) textures.push_back(texture);
		for (const auto& texture : textures) texture->ConvertStreamToPinned();
		std::vector<std::shared_ptr<Mesh>> meshes;
		for (const auto& [key, weak] : s_Meshes)
			if (auto mesh = weak.lock()) meshes.push_back(mesh);
		for (const auto& mesh : meshes) MaterializeMesh(mesh, true);

		Shutdown();
		s_Started = true;
		AssetLoader::Limits limits;
		limits.maxRequests = config.queue_requests;
		limits.maxPendingBytes = config.queue_mib * 1024ull * 1024;
		limits.maxCacheBytes = limits.maxPendingBytes;
#if PLATFORM_EMSCRIPTEN
		AssetLoader::Get().Initialize(limits, AssetLoader::Mode::Inline);
#else
		AssetLoader::Get().Initialize(limits);
#endif
		s_Config = config;
		s_Enabled = config.enabled;
		s_Manager = std::make_unique<AssetStreamingManager>();
		s_Manager->Configure(config);
		if (s_Enabled)
		{
			s_Uploads = std::make_unique<StreamedRHIUploadService>(*s_Manager);
			for (const TextureReactivation& source : s_ReactivationTextures)
			{
				auto texture = source.texture.lock();
				if (texture && source.scene == Scene::Active.get())
					RegisterTexture(texture, source.filePath, source.srgb, source.mipMap);
			}
			for (const auto& [weak, scene] : s_ReactivationMeshes)
			{
				auto mesh = weak.lock();
				if (mesh && scene == Scene::Active.get()) RegisterMesh(mesh);
			}
			s_ReactivationTextures.clear();
			s_ReactivationMeshes.clear();
		}
	}

	bool AssetStreamingRuntime::ApplyConfiguration(const AssetStreamingConfig& config, std::string& error)
	{
		if (!config.Validate(error)) return false;
		// Until Configure starts the runtime (engine startup, headless
		// runs) the configuration is only recorded.
		if (!s_Started)
		{
			s_Config = config;
			return true;
		}
		if (!s_Manager || config.enabled != Enabled())
		{
			Configure(config);
			return true;
		}
		s_Manager->Pump(Engine::GetTime());
		s_Manager->ApplyConfiguration(config);
		s_Config = config;
		return true;
	}

	void AssetStreamingRuntime::Shutdown()
	{
		s_Textures.clear();
		s_Meshes.clear();
		s_TextureStates.clear();
		s_MeshStates.clear();
		s_Uploads.reset();
		if (s_Manager)
			s_Manager->Shutdown();
		s_Manager.reset();
		s_Enabled = false;
		s_Started = false;
		s_ActiveFrame = nullptr;
	}

	bool AssetStreamingRuntime::Enabled()
	{
		return s_Enabled && s_Manager != nullptr;
	}

	const AssetStreamingConfig& AssetStreamingRuntime::Configuration()
	{
		return s_Config;
	}

	AssetStreamingManager* AssetStreamingRuntime::Manager()
	{
		return s_Manager.get();
	}

	StreamedRHIUploadService* AssetStreamingRuntime::Uploads()
	{
		return s_Uploads.get();
	}

	bool AssetStreamingRuntime::RegisterTexture(const std::shared_ptr<Texture>& texture,
		const std::string& filePath, bool srgb, bool mipMap)
	{
		if (!Enabled() || !texture || filePath.empty())
			return false;
		const std::string resolved = ResolveStreamAssetPath(filePath);
		uint64_t fileSize = 0;
		if (!AssetBackend::AssetSize(resolved, fileSize) || fileSize < Ktx2HeaderSize)
			return false;
		std::vector<unsigned char> header;
		std::string error;
		if (!AssetBackend::ReadAssetRange(resolved, 0, Ktx2HeaderSize, header, error))
			return false;
		if (!Ktx2Loader::Sniff(header.data(), header.size()))
		{
			AssetStreamDescriptor ordinary;
			ordinary.canonicalPath = resolved;
			ordinary.kind = AssetStreamKind::Texture;
			ordinary.decodedTexture = true;
			ordinary.srgb = srgb;
			ordinary.generateMips = mipMap;
			ordinary.baseLevel = 0;
			AssetStreamLevel fullSource;
			fullSource.sourceSize = fileSize;
			ordinary.levels.push_back(std::move(fullSource));
			AssetStreamRegistration registration = s_Manager->RegisterAsset(ordinary, texture);
			if (registration.generation == 0)
				return false;
			texture->InitializeStreamMetadata(registration, srgb ? TextureFormat::SRGB8_ALPHA8 : TextureFormat::RGBA8,
				0, 0, filePath, mipMap);
			s_Textures[registration.key] = texture;
			return true;
		}
		uint32_t levelCount = ReadU32(header.data() + 40);
		uint64_t indexSize = 80ull + (uint64_t)levelCount * 24;
		if (levelCount == 0 || indexSize > fileSize || indexSize > 4ull * 1024 * 1024)
			return false;
		if (!AssetBackend::ReadAssetRange(resolved, 0, (size_t)indexSize, header, error))
			return false;
		Ktx2StreamInfo info = InspectKtx2Stream(header.data(), header.size(), fileSize, s_Config.base_texture_size);
		if (!info.Valid())
			return false;

		AssetStreamDescriptor descriptor;
		descriptor.canonicalPath = resolved;
		descriptor.kind = AssetStreamKind::Texture;
		descriptor.baseLevel = info.baseLevel;
		descriptor.texture.Format = info.format;
		descriptor.texture.Name = filePath;
		descriptor.texture.Width = (int)info.width;
		descriptor.texture.Height = (int)info.height;
		descriptor.texture.MipLevels = (int)info.levels.size();
		descriptor.texture.Sampler.Filter = texture->GetFilterMode();
		descriptor.texture.Sampler.Wrap = texture->GetWrapMode();
		descriptor.texture.Sampler.BorderColor = texture->GetBorderColor();
		for (uint32_t i = 0; i <= info.baseLevel; ++i)
		{
			AssetStreamLevel level;
			if (i < info.baseLevel)
			{
				level.sourceOffset = info.levels[i].sourceOffset;
				level.sourceSize = info.levels[i].sourceSize;
				level.cpuBytes = info.levels[i].residentBytes;
				level.rhiBytes = info.levels[i].residentBytes;
				level.width = info.levels[i].width;
				level.height = info.levels[i].height;
			}
			else
			{
				uint64_t end = 0;
				level.sourceOffset = info.levels[i].sourceOffset;
				for (uint32_t tail = i; tail < info.levels.size(); ++tail)
				{
					const Ktx2StreamLevel& source = info.levels[tail];
					level.sourceOffset = std::min(level.sourceOffset, source.sourceOffset);
					end = std::max(end, source.sourceOffset + source.sourceSize);
					level.cpuBytes += source.residentBytes;
					level.rhiBytes += source.residentBytes;
					level.components.push_back({ source.sourceOffset, source.sourceSize, source.width, source.height });
				}
				level.sourceSize = end - level.sourceOffset;
				level.width = info.levels[i].width;
				level.height = info.levels[i].height;
			}
			descriptor.levels.push_back(std::move(level));
		}
		AssetStreamRegistration registration = s_Manager->RegisterAsset(descriptor, texture);
		if (registration.generation == 0)
			return false;
		texture->InitializeStreamMetadata(registration, info.format, (int)info.width, (int)info.height, filePath, mipMap);
		s_Textures[registration.key] = texture;
		return true;
	}

	void AssetStreamingRuntime::UnregisterTexture(const std::shared_ptr<Texture>& texture)
	{
		if (!texture || !texture->IsStreamed())
			return;
		const std::string key = texture->GetStreamRegistration().key;
		auto found = s_Textures.find(key);
		if (found != s_Textures.end() && found->second.lock().get() == texture.get())
		{
			if (s_Manager)
				s_Manager->UnregisterAsset(key);
			s_Textures.erase(found);
			s_TextureStates.erase(key);
		}
		texture->ConvertStreamToPinned();
	}

	void AssetStreamingRuntime::RecordTextureDemand(const std::shared_ptr<Texture>& texture,
		uint32_t desiredLevel, float coverage, bool visible, uint64_t frame, float time)
	{
		if (Enabled() && texture && texture->IsStreamed())
			s_Manager->RecordDemand(texture->GetStreamRegistration(), desiredLevel, coverage, visible, frame, time);
	}

	bool AssetStreamingRuntime::RegisterMesh(const std::shared_ptr<Mesh>& mesh)
	{
		if (!mesh || mesh->GetStreamContentKey().empty())
			return false;
		DdcStore ddc(DdcStore::ResolveRoot());
		std::string error;
		MeshStreamDescriptor source = LoadMeshStreamDescriptor(mesh->GetStreamContentKey(), ddc, error);
		if (!error.empty() || source.lods.empty())
		{
			FURYW << "Mesh stream descriptor " << mesh->GetStreamContentKey() << " under " << ddc.Root() << ": " << error;
			return false;
		}
		AssetStreamDescriptor descriptor;
		descriptor.kind = AssetStreamKind::Mesh;
		descriptor.streamMesh = true;
		descriptor.baseLevel = (uint32_t)source.lods.size() - 1;
		std::string packedKey = MeshStreamArtifactKey(source.contentKey);
		uint64_t packedSize = 0;
		descriptor.packed = AssetBackend::AssetSize(packedKey, packedSize, true);
		descriptor.canonicalPath = descriptor.packed ? packedKey : ddc.PathForKey(source.contentKey, ".mstr");
		for (const MeshStreamLodDescriptor& lod : source.lods)
		{
			AssetStreamLevel level;
			level.sourceOffset = lod.chunkOffset;
			level.sourceSize = lod.storedSize;
			level.uncompressedSize = lod.rawSize;
			level.cpuBytes = lod.rawSize;
			level.rhiBytes = lod.rawSize;
			level.codec = lod.codec;
			level.vertexLayout = lod.vertexLayout;
			level.vertexCount = lod.vertexCount;
			level.indexCount = lod.indexCount;
			level.integrity = lod.sha1;
			level.vertexChannels.push_back({ "stream_position", RHIBufferType::VERTEX, RHIBufferUsage::STATIC, 0,
				lod.vertexCount * 3 * sizeof(float), 0, true });
			auto appendLevelChannel = [&](const char* name, uint32_t flag, uint32_t components)
			{
				if ((lod.vertexLayout & flag) == 0)
					return;
				RHIBufferDesc desc;
				desc.Name = name;
				desc.Type = RHIBufferType::VERTEX;
				desc.Size = lod.vertexCount * components * sizeof(float);
				level.vertexChannels.push_back(desc);
			};
			appendLevelChannel("stream_normal", MeshStreamLayoutNormals, 3);
			appendLevelChannel("stream_tangent", MeshStreamLayoutTangents, 3);
			appendLevelChannel("stream_uv", MeshStreamLayoutUVs, 2);
			appendLevelChannel("stream_color", MeshStreamLayoutColors, 4);
			for (const auto& channel : level.vertexChannels)
				level.vertexBytes += channel.Size;
			level.indexBuffer.Size = lod.indexCount * sizeof(uint32_t);
			descriptor.levels.push_back(std::move(level));
		}
		descriptor.vertexChannels.push_back({ "stream_position", RHIBufferType::VERTEX, RHIBufferUsage::STATIC, 0,
			source.lods[0].vertexCount * 3 * sizeof(float), 0, true });
		auto appendChannel = [&](const char* name, uint32_t flag, uint32_t components)
		{
			if ((source.lods[0].vertexLayout & flag) == 0)
				return;
			RHIBufferDesc desc;
			desc.Name = name;
			desc.Type = RHIBufferType::VERTEX;
			desc.Size = source.lods[0].vertexCount * components * sizeof(float);
			descriptor.vertexChannels.push_back(desc);
		};
		appendChannel("stream_normal", MeshStreamLayoutNormals, 3);
		appendChannel("stream_tangent", MeshStreamLayoutTangents, 3);
		appendChannel("stream_uv", MeshStreamLayoutUVs, 2);
		appendChannel("stream_color", MeshStreamLayoutColors, 4);
		for (const auto& channel : descriptor.vertexChannels)
			descriptor.vertexBytes += channel.Size;
		descriptor.vertexBuffer.Size = descriptor.vertexBytes;
		descriptor.indexBuffer.Size = source.lods[0].indexCount * sizeof(uint32_t);
		AssetStreamRegistration registration;
		if (Enabled())
			registration = s_Manager->RegisterAsset(descriptor, mesh);
		else
		{
			registration.key = AssetStreamingManager::MakeKey(AssetStreamKind::Mesh, descriptor.canonicalPath);
			registration.generation = 1;
		}
		if (registration.generation == 0)
			return false;

		std::vector<std::shared_ptr<Mesh>> children;
		std::vector<float> thresholds;
		std::vector<bool> billboards;
		for (size_t i = 0; i < source.lods.size(); ++i)
		{
			auto shell = i == 0 ? mesh : Mesh::Create(mesh->GetName() + "/lod" + std::to_string(i));
			shell->InitializeStreamMetadata(registration, (uint32_t)i, source.lods[i].vertexLayout,
				source.lods[i].vertexCount, source.lods[i].indexCount, source.lods[i].bounds, source.lods[i].submeshes);
			if (i > 0)
			{
				children.push_back(shell);
				thresholds.push_back(source.lods[i].threshold);
				billboards.push_back(source.lods[i].billboard);
			}
		}
		mesh->InitializeStreamLodChain(children, thresholds, billboards);
		if (!Enabled())
			return MaterializeMesh(mesh, true);
		s_Meshes[registration.key] = mesh;
		return true;
	}

	void AssetStreamingRuntime::RecordMeshDemand(const std::shared_ptr<Mesh>& mesh,
		uint32_t desiredLevel, float coverage, bool visible, uint64_t frame, float time)
	{
		if (Enabled() && mesh && mesh->IsStreamed())
			s_Manager->RecordDemand(mesh->GetStreamRegistration(), desiredLevel, coverage, visible, frame, time);
	}

	int AssetStreamingRuntime::SelectMeshLod(const std::shared_ptr<Mesh>& mesh, uint32_t desiredLevel)
	{
		if (!Enabled() || !mesh || !mesh->IsStreamed())
			return (int)desiredLevel;
		AssetResidency residency = s_Manager->Residency(mesh->GetStreamRegistration().key);
		if (!residency.baseReady)
			return -1;
		size_t count = mesh->GetLodCount();
		if (count == 0)
			return -1;
		desiredLevel = std::min<uint32_t>(desiredLevel, (uint32_t)count - 1);
		if (desiredLevel < residency.residentLevels.size() && residency.residentLevels[desiredLevel])
			return (int)desiredLevel;
		for (size_t lod = desiredLevel + 1; lod < count; ++lod)
			if (lod < residency.residentLevels.size() && residency.residentLevels[lod])
				return (int)lod;
		for (size_t lod = count; lod-- > 0;)
			if (lod < residency.residentLevels.size() && residency.residentLevels[lod])
				return (int)lod;
		return -1;
	}

	std::vector<int> AssetStreamingRuntime::ResolveMeshLods(const std::shared_ptr<Mesh>& mesh)
	{
		std::vector<int> resolved;
		if (!Enabled() || !mesh || !mesh->IsStreamed())
			return resolved;
		resolved.reserve(mesh->GetLodCount());
		for (uint32_t lod = 0; lod < mesh->GetLodCount(); ++lod)
			resolved.push_back(SelectMeshLod(mesh, lod));
		return resolved;
	}

	bool AssetStreamingRuntime::MaterializeMesh(const std::shared_ptr<Mesh>& mesh, bool preserveContentKey)
	{
		if (!mesh || !mesh->IsStreamed())
			return true;
		const std::string registrationKey = mesh->GetStreamRegistration().key;
		std::shared_ptr<Mesh> root = mesh;
		if (auto found = s_Meshes.find(registrationKey); found != s_Meshes.end())
			if (auto registered = found->second.lock())
				root = registered;
		DdcStore ddc(DdcStore::ResolveRoot());
		std::string error;
		MeshStreamDescriptor source = LoadMeshStreamDescriptor(root->GetStreamContentKey(), ddc, error);
		if (!error.empty() || source.lods.size() != root->GetLodCount())
			return false;
		std::vector<MeshStreamReadResult> payloads;
		payloads.reserve(source.lods.size());
		for (uint32_t lod = 0; lod < root->GetLodCount(); ++lod)
		{
			MeshStreamReadResult payload = LoadMeshStreamLod(source, lod, ddc, error);
			if (!payload.Valid())
				return false;
			payloads.push_back(std::move(payload));
		}
		for (uint32_t lod = 0; lod < root->GetLodCount(); ++lod)
		{
			auto shell = root->GetLodMesh(lod);
			MeshStreamReadResult& payload = payloads[lod];
			shell->Positions.Data = std::move(payload.data.positions);
			shell->Normals.Data = std::move(payload.data.normals);
			shell->Tangents.Data = std::move(payload.data.tangents);
			shell->UVs.Data = std::move(payload.data.uvs);
			shell->Colors.Data = std::move(payload.data.colors);
			shell->Indices.Data = std::move(payload.data.indices);
			shell->ClearSubMeshes();
			for (const auto& range : payload.data.submeshes)
			{
				auto submesh = SubMesh::Create();
				submesh->Indices.Data.assign(shell->Indices.Data.begin() + range.firstIndex,
					shell->Indices.Data.begin() + range.firstIndex + range.indexCount);
				shell->AddSubMesh(submesh);
			}
			shell->ConvertStreamToPinned(preserveContentKey);
			shell->SetDirty();
			shell->Positions.SetDirty();
			shell->Normals.SetDirty();
			shell->Tangents.SetDirty();
			shell->UVs.SetDirty();
			shell->Colors.SetDirty();
			shell->Indices.SetDirty();
		}
		if (s_Manager)
			s_Manager->UnregisterAsset(registrationKey);
		s_Meshes.erase(registrationKey);
		return true;
	}

	void AssetStreamingRuntime::Pump(float time)
	{
		if (!s_Manager)
			return;
		if (s_Uploads)
			s_Uploads->Pump();
		s_Manager->Pump(time);
		SyncTextures();
		SyncMeshes();
		if (s_Manager)
		{
			AssetStreamPoolStats texture = s_Manager->PoolStats(AssetStreamKind::Texture);
			AssetStreamPoolStats mesh = s_Manager->PoolStats(AssetStreamKind::Mesh);
			AssetStreamCounters counters = s_Manager->Counters();
			FURY_PLOT("Streaming.Texture.ResidentBytes", (double)texture.residentBytes);
			FURY_PLOT("Streaming.Texture.ReservedBytes", (double)texture.reservedBytes);
			FURY_PLOT("Streaming.Texture.BaseBytes", (double)texture.baseBytes);
			FURY_PLOT("Streaming.Texture.PeakBytes", (double)texture.peakBytes);
			FURY_PLOT("Streaming.Mesh.ResidentBytes", (double)mesh.residentBytes);
			FURY_PLOT("Streaming.Mesh.ReservedBytes", (double)mesh.reservedBytes);
			FURY_PLOT("Streaming.Mesh.BaseBytes", (double)mesh.baseBytes);
			FURY_PLOT("Streaming.Mesh.PeakBytes", (double)mesh.peakBytes);
			FURY_PLOT("Streaming.QueuedReads", (double)texture.queuedReads);
			FURY_PLOT("Streaming.QueuedUploads", (double)(texture.queuedUploads + mesh.queuedUploads));
			FURY_PLOT("Streaming.Promotions", (double)counters.promotions);
			FURY_PLOT("Streaming.Evictions", (double)counters.evictions);
			FURY_PLOT("Streaming.Failures", (double)counters.failures);
			FURY_PLOT("Streaming.StaleResults", (double)counters.staleResults);
			uint64_t fallbacks = 0;
			for (const auto& [key, weak] : s_Textures)
			{
				AssetResidency residency = s_Manager->Residency(key);
				fallbacks += residency.baseReady && residency.residentFinest != residency.desiredLevel ? 1 : 0;
			}
			for (const auto& [key, weak] : s_Meshes)
			{
				AssetResidency residency = s_Manager->Residency(key);
				fallbacks += residency.baseReady && residency.residentFinest != residency.desiredLevel ? 1 : 0;
			}
			FURY_PLOT("Streaming.Fallbacks", (double)fallbacks);
		}
	}

	void AssetStreamingRuntime::CompleteFrame(uint64_t frame)
	{
		if (s_Uploads)
			s_Uploads->CompleteFrame(frame);
	}

	void AssetStreamingRuntime::Flush(bool fullDetail)
	{
		if (!s_Manager)
			return;
		s_Manager->FlushStreaming(fullDetail);
		if (s_Uploads)
			s_Uploads->Pump();
		SyncTextures();
		SyncMeshes();
	}

	void AssetStreamingRuntime::RetainFrame(FramePacket& packet)
	{
		if (!s_Uploads)
			return;
		for (auto& [key, weak] : s_Textures)
		{
			auto texture = weak.lock();
			if (!texture)
				continue;
			auto generation = s_Uploads->Current(key, s_Manager->Residency(key).residentFinest);
			if (generation)
			{
				packet.streamedTextures[key] = generation;
				packet.streamedResources.push_back(generation);
			}
		}
		for (auto& [key, weak] : s_Meshes)
		{
			auto root = weak.lock();
			if (!root)
				continue;
			for (uint32_t lod = 0; lod < root->GetLodCount(); ++lod)
			{
				auto generation = s_Uploads->Current(key, lod);
				if (generation)
					packet.streamedResources.push_back(generation);
			}
		}
	}

	void AssetStreamingRuntime::ActivateFrame(const FramePacket& packet)
	{
		s_ActiveFrame = &packet;
	}

	void AssetStreamingRuntime::DeactivateFrame()
	{
		s_ActiveFrame = nullptr;
	}

	RHITextureRef AssetStreamingRuntime::ResolveStreamTexture(const std::string& key, const RHITextureRef& fallback)
	{
		if (s_ActiveFrame)
		{
			auto found = s_ActiveFrame->streamedTextures.find(key);
			if (found != s_ActiveFrame->streamedTextures.end() && found->second)
				return found->second->texture;
		}
		return fallback;
	}
}
