#include "Fury/InstancedMeshStreamer.h"
#include "Fury/RenderThread.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "Fury/Log.h"
#include "Fury/Mesh.h"
#include "Fury/RenderUtil.h"
#include "Fury/Shader.h"
#include "Fury/RHI/RHIDevice.h"
#include "Fury/RHI/RHICommandList.h"
#include "Fury/RHI/OpenGL/GLInputAssembler.h"

namespace fury
{
	namespace
	{
		const char *const kInstanceAttrNames[4] = {
			"instance_row0", "instance_row1", "instance_row2", "instance_row3"
		};
	}

	InstancedMeshStreamer &InstancedMeshStreamer::Get()
	{
		static InstancedMeshStreamer s_Instance;
		return s_Instance;
	}

	bool InstancedMeshStreamer::SSBOAvailable() const
	{
		if (m_SsboAvailable < 0)
		{
			m_SsboAvailable = 0;
			if (GRHIDevice != nullptr && GRHIDevice->GetCapabilities().SupportsSSBO)
				m_SsboAvailable = 1;
		}
		return m_SsboAvailable != 0;
	}

	bool InstancedMeshStreamer::UseSSBO() const
	{
		const char *env = std::getenv("FURY_INSTANCE_SSBO");
		if (env != nullptr && env[0] != '\0')
			return env[0] == '1' && SSBOAvailable();
		return SSBOAvailable();
	}

	void InstancedMeshStreamer::DeleteBuffers()
	{
		m_StreamBuffers.clear();
	}

	void InstancedMeshStreamer::BeginFrame(std::uint64_t frameIndex)
	{
		if (frameIndex < m_FrameIndex) m_StreamBuffers.clear();
		m_FrameIndex = frameIndex;
		m_StreamBuffers.erase(std::remove_if(m_StreamBuffers.begin(), m_StreamBuffers.end(),
			[frameIndex](const StreamBuffer &entry) {
				return frameIndex > entry.LastUsedFrame && frameIndex - entry.LastUsedFrame > 4;
			}), m_StreamBuffers.end());
	}

	void InstancedMeshStreamer::EnsureStreamBuffer(RHIBufferRef &buffer, RHIBufferType type, const char *name)
	{
		if (buffer != nullptr)
			return;
		// Created empty; each Update reallocs to the frame's matrix count.
		RHIBufferDesc desc;
		desc.Name = name;
		desc.Type = type;
		desc.Usage = RHIBufferUsage::DYNAMIC;
		desc.Size = 0;
		buffer = GRHIDevice->CreateBuffer(desc);
	}

	RHIBufferRef InstancedMeshStreamer::GetStreamBuffer(RHIBufferType type, const char *name,
		const std::vector<Matrix4> &matrices)
	{
		const void *source = matrices.data();
		for (auto &entry : m_StreamBuffers)
		{
			if (entry.Source != source || entry.Type != type) continue;
			if (entry.Contents.size() == matrices.size()
				&& std::memcmp(entry.Contents.data(), matrices.data(), matrices.size() * sizeof(Matrix4)) == 0)
			{
				entry.LastUsedFrame = m_FrameIndex;
				return entry.Buffer;
			}
			EnsureStreamBuffer(entry.Buffer, type, name);
			GRHIDevice->UpdateBuffer(entry.Buffer, matrices.data(), matrices.size() * sizeof(Matrix4));
			entry.Contents = matrices;
			entry.LastUsedFrame = m_FrameIndex;
			return entry.Buffer;
		}

		StreamBuffer entry;
		entry.Source = source;
		entry.Type = type;
		EnsureStreamBuffer(entry.Buffer, type, name);
		GRHIDevice->UpdateBuffer(entry.Buffer, matrices.data(), matrices.size() * sizeof(Matrix4));
		entry.Contents = matrices;
		entry.LastUsedFrame = m_FrameIndex;
		m_StreamBuffers.push_back(std::move(entry));
		return m_StreamBuffers.back().Buffer;
	}

	void InstancedMeshStreamer::DrawInstanced(const std::shared_ptr<Shader> &shader,
		const std::shared_ptr<Mesh> &mesh, int subMesh,
		const std::vector<Matrix4> &matrices)
	{
		FURY_RHI_THREAD_GUARD();
		if (matrices.empty() || mesh == nullptr || shader == nullptr)
			return;
		if (GRHIDevice == nullptr)
			return;

		shader->BindMesh(mesh);
		if (subMesh >= 0)
			shader->BindSubMesh(mesh, static_cast<unsigned int>(subMesh));

		auto *cmd = GRHIDevice->GetCommandList();
		const unsigned int instanceCount = static_cast<unsigned int>(matrices.size());
		auto sub = subMesh >= 0 ? mesh->GetSubMeshAt(subMesh) : nullptr;
		const unsigned int indexCount = sub ? sub->GetIndexCount() : mesh->GetIndexCount();
		const unsigned int firstIndex = sub ? sub->GetFirstIndex() : 0;

		if (UseSSBO())
		{
			auto buffer = GetStreamBuffer(RHIBufferType::STORAGE, "instance_ssbo", matrices);
			// binding point 2 matches layout(std430, binding = 2) in the shaders
			cmd->SetStorageBufferNamed("InstanceBuffer", 2, buffer);
			cmd->DrawIndexedInstanced(indexCount, instanceCount, firstIndex);
			cmd->SetStorageBufferNamed("InstanceBuffer", 2, nullptr);
		}
		else
		{
			auto buffer = GetStreamBuffer(RHIBufferType::VERTEX, "instance_vbo", matrices);

			{
				// Not an INSTANCED shader -- refuse to draw garbage.
				const bool hasInstancing = shader->GetRHIModule() != nullptr
					&& shader->GetRHIModule()->ResolveAttribLocation(kInstanceAttrNames[0]) >= 0;
				if (!hasInstancing)
				{
					FURYW << "DrawInstanced: shader '" << shader->GetName() << "' has no instance_row0 attribute!";
					return;
				}
				cmd->SetInstanceMatrixStream(buffer, kInstanceAttrNames);
			}

			cmd->DrawIndexedInstanced(indexCount, instanceCount, firstIndex);

			// Reset the instance stream so later non-instanced draws are
			// unaffected.
			cmd->SetInstanceMatrixStream(nullptr, kInstanceAttrNames);
		}

		RenderUtil::Instance()->IncreaseDrawCall();
		RenderUtil::Instance()->IncreaseTriangleCount(indexCount * instanceCount);
	}
}
