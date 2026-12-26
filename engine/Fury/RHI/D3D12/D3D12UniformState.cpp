#include "Fury/RHI/D3D12/D3D12UniformState.h"

#if FURY_RHI_D3D12

#include <cstring>

namespace fury
{
	void D3D12UniformState::Reset(const D3D12ShaderModuleRef &module)
	{
		if (m_Module == module) return;
		m_Module = module;
		m_Shadows.clear();
		if (!m_Module) return;
		const auto &resources = m_Module->GetSidecar().resources;
		for (size_t index = 0; index < resources.size(); ++index)
		{
			const auto &resource = resources[index];
			if (!resource.isGlobals) continue;
			Shadow shadow;
			shadow.ResourceIndex = static_cast<uint32_t>(index);
			shadow.RootParameterIndex = m_Module->GetResourceBinding(index).rootParameterIndex;
			std::string error;
			(void)SeedD3D12ConstantBufferDefaults(resource, shadow.Bytes, error);
			m_Shadows.push_back(std::move(shadow));
		}
	}

	void D3D12UniformState::Write(RHIUniformHandle handle, const void *data, size_t size)
	{
		if (!m_Module || data == nullptr || size == 0) return;
		const D3D12UniformInfo *info = m_Module->GetUniformInfo(handle);
		if (info == nullptr || info->kind != D3D12UniformKind::ConstantBufferMember) return;
		for (const auto &location : info->locations)
			for (auto &shadow : m_Shadows)
			{
				if (shadow.ResourceIndex != location.resourceIndex || location.offset > shadow.Bytes.size()
					|| location.size > shadow.Bytes.size() - location.offset)
					continue;
				const size_t bytes = std::min(size, static_cast<size_t>(location.size));
				std::memcpy(shadow.Bytes.data() + location.offset, data, bytes);
			}
	}

	void D3D12UniformState::Write(const std::string &name, const void *data, size_t size)
	{
		if (m_Module) Write(m_Module->ResolveUniform(name), data, size);
	}

	std::vector<D3D12GlobalUpload> D3D12UniformState::Upload(D3D12UploadArena &arena) const
	{
		std::vector<D3D12GlobalUpload> out;
		for (const auto &shadow : m_Shadows)
		{
			if (shadow.RootParameterIndex < 0 || shadow.Bytes.empty()) continue;
			auto allocation = arena.Allocate(shadow.Bytes.size());
			if (!allocation) continue;
			std::memcpy(allocation.Cpu, shadow.Bytes.data(), shadow.Bytes.size());
			out.push_back({ shadow.ResourceIndex, shadow.RootParameterIndex, allocation.Gpu });
		}
		return out;
	}
}

#endif // FURY_RHI_D3D12
