#include "StreamedRHIResources.h"

#include <algorithm>
#include <limits>

#include "Fury/Profiler.h"
#include "Fury/RHI/RHIDevice.h"
#include "Fury/RenderThread.h"
#include "Fury/MeshStreamPayload.h"
#include "Fury/TexturePayload.h"

namespace fury
{
	StreamedRHIUploadService::StreamedRHIUploadService(AssetStreamingManager& manager)
		: m_Manager(manager)
	{
		m_Retirement.SetReleaseHandler([](StreamedRHIGeneration generation)
		{
			RHIDevice* device = GRHIDevice;
			RenderThread::Get().EnqueueJob([generation = std::move(generation), device]()
			{
				if (device)
					device->RetainResourceForFrame(generation);
			});
		});
		m_Manager.SetUploadHandler([this](AssetStreamUpload&& upload) { Submit(std::move(upload)); }, [this]()
		{
			WaitForIdle();
			Pump();
		});
		m_Manager.SetResidencyHandlers(
			[this](const AssetStreamRegistration& registration, uint32_t detail) { ReleaseResidency(registration, detail); },
			[this](const std::string& key) { ReleaseAsset(key); });
	}

	StreamedRHIUploadService::~StreamedRHIUploadService()
	{
		Shutdown();
	}

	void StreamedRHIUploadService::Submit(AssetStreamUpload&& upload)
	{
		if (m_Shutdown || !upload.descriptor)
			return;
		if (upload.descriptor->kind == AssetStreamKind::Texture && !upload.texturePayload)
		{
			const uint32_t detail = upload.detail;
			const uint32_t base = upload.descriptor->baseLevel;
			TextureHistory& history = m_Textures[upload.registration.key];
			history.registration = upload.registration;
			history.descriptor = upload.descriptor;
			auto bytes = std::make_shared<std::vector<unsigned char>>(std::move(upload.bytes));
			if (detail == base)
				history.baseBytes = std::move(bytes);
			else
				history.highBytes[detail] = std::move(bytes);
			std::shared_ptr<TextureJob> job = BuildTextureJob(upload.registration, detail, detail);
			if (!job)
			{
				Completion completion;
				completion.registration = upload.registration;
				completion.detail = detail;
				completion.finestDetail = detail;
				completion.texture = true;
				completion.error = "incomplete streamed texture prefix";
				std::lock_guard<std::mutex> lock(m_MailboxMutex);
				m_Completions.push_back(std::move(completion));
				return;
			}
			RenderThread::Get().EnqueueJob([this, job]() { ExecuteTexture(job); });
			return;
		}
		auto owned = std::make_shared<AssetStreamUpload>(std::move(upload));
		RenderThread::Get().EnqueueJob([this, owned]() { ExecuteUpload(owned); });
	}

	std::shared_ptr<StreamedRHIUploadService::TextureJob> StreamedRHIUploadService::BuildTextureJob(
		const AssetStreamRegistration& registration, uint32_t finestDetail, uint32_t ackDetail)
	{
		auto found = m_Textures.find(registration.key);
		if (found == m_Textures.end())
			return nullptr;
		TextureHistory& history = found->second;
		const auto& descriptor = history.descriptor;
		if (!descriptor || history.registration.generation != registration.generation ||
			descriptor->levels.size() != descriptor->baseLevel + 1 || finestDetail > descriptor->baseLevel || !history.baseBytes)
			return nullptr;
		const AssetStreamLevel& base = descriptor->levels[descriptor->baseLevel];
		if (base.components.empty())
			return nullptr;
		auto job = std::make_shared<TextureJob>();
		job->registration = registration;
		job->descriptor = descriptor;
		job->finestDetail = finestDetail;
		job->ackDetail = ackDetail;
		for (uint32_t detail = finestDetail; detail < descriptor->baseLevel; ++detail)
		{
			auto bytes = history.highBytes.find(detail);
			if (bytes == history.highBytes.end())
				return nullptr;
			TextureJobLevel level;
			level.width = descriptor->levels[detail].width;
			level.height = descriptor->levels[detail].height;
			level.dataSize = descriptor->levels[detail].sourceSize;
			level.bytes = bytes->second;
			job->levels.push_back(std::move(level));
		}
		for (const AssetStreamComponent& component : base.components)
		{
			if (component.sourceOffset < base.sourceOffset ||
				component.sourceOffset - base.sourceOffset > history.baseBytes->size() ||
				component.sourceSize > history.baseBytes->size() - (component.sourceOffset - base.sourceOffset))
				return nullptr;
			TextureJobLevel level;
			level.width = component.width;
			level.height = component.height;
			level.dataOffset = component.sourceOffset - base.sourceOffset;
			level.dataSize = component.sourceSize;
			level.bytes = history.baseBytes;
			job->levels.push_back(std::move(level));
		}
		if (job->levels.empty())
			return nullptr;
		return job;
	}

	void StreamedRHIUploadService::ExecuteTexture(const std::shared_ptr<TextureJob>& job)
	{
		FURY_ZONE_NAMED("Streaming.Upload");
		Completion completion;
		completion.registration = job->registration;
		completion.detail = job->ackDetail;
		completion.finestDetail = job->finestDetail;
		completion.texture = true;
		RHIDevice* device = GRHIDevice;
		if (!device)
			completion.error = "RHI device is unavailable";
		else
		{
			RHITextureDesc desc = job->descriptor->texture;
			desc.Width = (int)job->levels[0].width;
			desc.Height = (int)job->levels[0].height;
			desc.MipLevels = (int)job->levels.size();
			desc.Sampler.BaseMipLevel = 0;
			desc.Sampler.MaxMipLevel = desc.MipLevels - 1;
			if (desc.Name.empty())
				desc.Name = job->descriptor->canonicalPath;
			RHITextureRef texture = device->CreateTexture(desc);
			if (!texture)
				completion.error = "streamed texture allocation failed";
			else
			{
				std::vector<RHITextureLevelUpload> uploads(job->levels.size());
				for (size_t i = 0; i < job->levels.size(); ++i)
				{
					const TextureJobLevel& level = job->levels[i];
					uploads[i].Data = level.bytes->data() + level.dataOffset;
					uploads[i].Size = level.dataSize;
					uploads[i].MipLevel = (int)i;
				}
				bool sizesValid = true;
				for (const TextureJobLevel& level : job->levels)
					if (ExpectedTextureLevelBytes(desc.Format, level.width, level.height) != level.dataSize)
						sizesValid = false;
				if (!sizesValid || !device->UpdateTextureLevels(texture, uploads.data(), uploads.size()))
					completion.error = "streamed texture upload failed";
				else
				{
					auto generation = std::make_shared<StreamedRHIResourceGeneration>();
					generation->registration = job->registration;
					generation->detail = job->finestDetail;
					generation->texture = std::move(texture);
					generation->rhiBytes = EstimateStreamedTextureBytes(desc);
					completion.generation = std::move(generation);
					completion.success = true;
					if (job->ackDetail < job->descriptor->levels.size())
						completion.actualRhiBytes = job->descriptor->levels[job->ackDetail].rhiBytes;
				}
			}
		}
		std::lock_guard<std::mutex> lock(m_MailboxMutex);
		m_Completions.push_back(std::move(completion));
	}

	void StreamedRHIUploadService::ExecuteUpload(const std::shared_ptr<AssetStreamUpload>& upload)
	{
		FURY_ZONE_NAMED("Streaming.Upload");
		Completion completion;
		completion.registration = upload->registration;
		completion.detail = upload->detail;
		RHIDevice* device = GRHIDevice;
		if (!device || !upload->descriptor)
			completion.error = "RHI device is unavailable";
		else if (upload->meshPayload)
		{
			const MeshStreamLodData& payload = *upload->meshPayload;
			const AssetStreamLevel& level = upload->descriptor->levels[upload->detail];
			std::vector<const std::vector<float>*> channels = { &payload.positions };
			if (!payload.normals.empty()) channels.push_back(&payload.normals);
			if (!payload.tangents.empty()) channels.push_back(&payload.tangents);
			if (!payload.uvs.empty()) channels.push_back(&payload.uvs);
			if (!payload.colors.empty()) channels.push_back(&payload.colors);
			if (channels.size() != level.vertexChannels.size())
				completion.error = "streamed mesh channel count mismatch";
			else
			{
				auto generation = std::make_shared<StreamedRHIResourceGeneration>();
				generation->registration = upload->registration;
				generation->detail = upload->detail;
				for (size_t i = 0; i < channels.size(); ++i)
				{
					RHIBufferDesc desc = level.vertexChannels[i];
					desc.Type = RHIBufferType::VERTEX;
					if (desc.Size != channels[i]->size() * sizeof(float))
					{
						completion.error = "streamed mesh channel size mismatch";
						break;
					}
					generation->vertexBuffers.push_back(device->CreateBuffer(desc, channels[i]->data()));
				}
				if (completion.error.empty() && (generation->vertexBuffers.empty() ||
					std::any_of(generation->vertexBuffers.begin(), generation->vertexBuffers.end(), [](const auto& buffer) { return buffer == nullptr; })))
					completion.error = "streamed mesh buffer allocation failed";
				if (completion.error.empty())
				{
					generation->vertexBuffer = generation->vertexBuffers[0];
					RHIBufferDesc indexDesc = level.indexBuffer;
					indexDesc.Type = RHIBufferType::INDEX;
					if (indexDesc.Size != payload.indices.size() * sizeof(uint32_t))
						completion.error = "streamed mesh index size mismatch";
					else
					{
						generation->indexBuffer = device->CreateBuffer(indexDesc, payload.indices.data());
						if (!generation->indexBuffer)
							completion.error = "streamed mesh index allocation failed";
						else
						{
							generation->rhiBytes = indexDesc.Size;
							for (const auto& channel : level.vertexChannels)
								generation->rhiBytes += channel.Size;
							completion.actualRhiBytes = generation->rhiBytes;
							completion.generation = std::move(generation);
							completion.success = true;
						}
					}
				}
			}
		}
		else if (upload->texturePayload)
		{
			const TexturePayload& payload = *upload->texturePayload;
			RHITextureDesc desc = upload->descriptor->texture;
			desc.Name = upload->descriptor->canonicalPath;
			desc.Format = payload.format;
			desc.Width = (int)payload.width;
			desc.Height = (int)payload.height;
			desc.MipLevels = (int)payload.levels.size();
			desc.Sampler.BaseMipLevel = 0;
			desc.Sampler.MaxMipLevel = desc.MipLevels - 1;
			RHITextureRef texture = device->CreateTexture(desc);
			if (!texture)
				completion.error = "decoded texture allocation failed";
			else
			{
				std::vector<RHITextureLevelUpload> levels(payload.levels.size());
				for (size_t i = 0; i < payload.levels.size(); ++i)
				{
					levels[i].Data = payload.levels[i].bytes.data();
					levels[i].Size = payload.levels[i].bytes.size();
					levels[i].MipLevel = (int)i;
				}
				if (!device->UpdateTextureLevels(texture, levels.data(), levels.size()))
					completion.error = "decoded texture upload failed";
				else
				{
					auto generation = std::make_shared<StreamedRHIResourceGeneration>();
					generation->registration = upload->registration;
					generation->detail = upload->detail;
					generation->texture = std::move(texture);
					generation->rhiBytes = EstimateStreamedTextureBytes(desc);
					completion.actualRhiBytes = generation->rhiBytes;
					completion.generation = std::move(generation);
					completion.success = true;
				}
			}
		}
		else
		{
			size_t vertexBytes = upload->descriptor->vertexBytes;
			if (vertexBytes == 0)
				vertexBytes = upload->bytes.size() - std::min(upload->bytes.size(), upload->descriptor->indexBuffer.Size);
			size_t channelBytes = 0;
			for (const auto& channel : upload->descriptor->vertexChannels)
				channelBytes += channel.Size;
			bool layoutValid = vertexBytes <= upload->bytes.size() &&
				upload->descriptor->indexBuffer.Size == upload->bytes.size() - vertexBytes &&
				(upload->descriptor->vertexChannels.empty() ? upload->descriptor->vertexBuffer.Size == vertexBytes : channelBytes == vertexBytes);
			if (!layoutValid)
				completion.error = "streamed mesh payload layout mismatch";
			else
			{
				auto generation = std::make_shared<StreamedRHIResourceGeneration>();
				generation->registration = upload->registration;
				generation->detail = upload->detail;
				if (upload->descriptor->vertexChannels.empty())
				{
					RHIBufferDesc vertexDesc = upload->descriptor->vertexBuffer;
					vertexDesc.Type = RHIBufferType::VERTEX;
					generation->vertexBuffer = device->CreateBuffer(vertexDesc, upload->bytes.data());
				}
				else
				{
					size_t offset = 0;
					for (const auto& channelDesc : upload->descriptor->vertexChannels)
					{
						RHIBufferDesc desc = channelDesc;
						desc.Type = RHIBufferType::VERTEX;
						auto buffer = device->CreateBuffer(desc, upload->bytes.data() + offset);
						generation->vertexBuffers.push_back(buffer);
						offset += channelDesc.Size;
					}
					if (!generation->vertexBuffers.empty())
						generation->vertexBuffer = generation->vertexBuffers[0];
				}
				if (upload->descriptor->indexBuffer.Size > 0)
				{
					RHIBufferDesc indexDesc = upload->descriptor->indexBuffer;
					indexDesc.Type = RHIBufferType::INDEX;
					generation->indexBuffer = device->CreateBuffer(indexDesc, upload->bytes.data() + vertexBytes);
				}
				bool channelsValid = upload->descriptor->vertexChannels.empty() ||
					(upload->descriptor->vertexChannels.size() == generation->vertexBuffers.size() &&
						std::all_of(generation->vertexBuffers.begin(), generation->vertexBuffers.end(), [](const auto& buffer) { return buffer != nullptr; }));
				if (!generation->vertexBuffer || !channelsValid || (upload->descriptor->indexBuffer.Size > 0 && !generation->indexBuffer))
					completion.error = "streamed mesh buffer allocation failed";
				else
				{
					generation->rhiBytes = upload->bytes.size();
					completion.actualRhiBytes = generation->rhiBytes;
					completion.generation = std::move(generation);
					completion.success = true;
				}
			}
		}
		std::lock_guard<std::mutex> lock(m_MailboxMutex);
		m_Completions.push_back(std::move(completion));
	}

	void StreamedRHIUploadService::Pump()
	{
		std::vector<Completion> completions;
		{
			std::lock_guard<std::mutex> lock(m_MailboxMutex);
			completions.swap(m_Completions);
		}
		for (Completion& completion : completions)
		{
			AssetStreamUploadAck ack;
			ack.registration = completion.registration;
			ack.detail = completion.detail;
			ack.actualRhiBytes = completion.actualRhiBytes;
			ack.success = completion.success && completion.generation != nullptr;
			ack.error = completion.error;
			bool current = m_Manager.Residency(completion.registration.key).generation == completion.registration.generation;
			if (ack.success && current)
			{
				std::vector<StreamedRHIGeneration> retired;
				auto retireUnique = [&](StreamedRHIGeneration old)
				{
					if (old && std::find_if(retired.begin(), retired.end(), [&](const auto& value) { return value.get() == old.get(); }) == retired.end())
						retired.push_back(std::move(old));
				};
				if (completion.texture)
				{
					auto history = m_Textures.find(completion.registration.key);
					if (history != m_Textures.end())
					{
						for (uint32_t detail = completion.finestDetail; detail < history->second.descriptor->levels.size(); ++detail)
							retireUnique(m_Table.PublishAt(completion.registration, detail, completion.generation));
					}
				}
				else
					retireUnique(m_Table.Publish(completion.generation));
				for (auto& old : retired)
					m_Retirement.Retire(std::move(old), m_Frame);
			}
			else if (ack.success)
			{
				ack.success = false;
				ack.error = "stale streamed upload";
			}
			if (completion.detail != std::numeric_limits<uint32_t>::max())
				m_Manager.AcknowledgeUpload(ack);
		}
	}

	void StreamedRHIUploadService::CompleteFrame(uint64_t frame)
	{
		m_Frame = std::max(m_Frame, frame);
		m_Retirement.CompleteFrame(m_Frame);
	}

	void StreamedRHIUploadService::ReleaseResidency(const AssetStreamRegistration& registration, uint32_t detail)
	{
		auto history = m_Textures.find(registration.key);
		if (history == m_Textures.end())
		{
			m_Retirement.Retire(m_Table.Remove(registration, detail), m_Frame);
			return;
		}
		if (detail >= history->second.descriptor->baseLevel)
			return;
		history->second.highBytes.erase(detail);
		std::shared_ptr<TextureJob> job = BuildTextureJob(registration, detail + 1, std::numeric_limits<uint32_t>::max());
		if (job)
			RenderThread::Get().EnqueueJob([this, job]() { ExecuteTexture(job); });
		m_Retirement.Retire(m_Table.Remove(registration, detail), m_Frame);
	}

	void StreamedRHIUploadService::ReleaseAsset(const std::string& key)
	{
		m_Textures.erase(key);
		for (auto& generation : m_Table.RemoveAsset(key))
			m_Retirement.Retire(std::move(generation), m_Frame);
	}

	void StreamedRHIUploadService::WaitForIdle()
	{
		RenderThread::Get().Flush();
	}

	void StreamedRHIUploadService::Shutdown()
	{
		if (m_Shutdown)
			return;
		m_Shutdown = true;
		WaitForIdle();
		m_Textures.clear();
		for (auto& generation : m_Table.RemoveAll())
			m_Retirement.Retire(std::move(generation), m_Frame);
		CompleteFrame(m_Frame + 1);
		WaitForIdle();
		{
			std::lock_guard<std::mutex> lock(m_MailboxMutex);
			m_Completions.clear();
		}
	}
}
