#include "Fury/RHI/WebGPU/WebGPUShaderModule.h"

namespace fury
{
	WebGPUShaderModule::WebGPUShaderModule(webgpu::WgpuContext& context, const ShaderModuleCompile& compiled,
		WGPUShaderModule vertex, WGPUShaderModule fragment)
		: m_Context(&context), m_Vertex(vertex), m_Fragment(fragment)
	{
		m_Stages[0] = compiled.vertex;
		m_Stages[1] = compiled.fragment;
		m_Valid = compiled.ok && m_Vertex != nullptr && m_Fragment != nullptr;
		for (int stageIndex = 0; stageIndex < 2; ++stageIndex)
		{
			for (const auto& binding : m_Stages[stageIndex].wgslBindings)
			{
				if (binding.resourceType.find("texture") == std::string::npos) continue;
				std::string name = binding.name;
				const std::string suffix = "_image";
				if (name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
					name.erase(name.size() - suffix.size());
				bool exists = false;
				for (const auto& resource : m_Resources) exists = exists || resource.Name == name;
				if (!exists) m_Resources.push_back({ name });
			}
			for (const auto& member : m_Stages[stageIndex].globals)
			{
				UniformEntry* entry = nullptr;
				for (auto& candidate : m_Uniforms)
					if (candidate.Name == member.name) { entry = &candidate; break; }
				if (entry == nullptr)
				{
					m_Uniforms.push_back({ member.name, nullptr, nullptr });
					entry = &m_Uniforms.back();
				}
				if (stageIndex == 0) entry->Vertex = &member;
				else entry->Fragment = &member;
			}
		}
	}

	WebGPUShaderModule::~WebGPUShaderModule()
	{
		const uint64_t serial = m_Context->SubmittedSerial;
		WGPUShaderModule vertex = m_Vertex;
		WGPUShaderModule fragment = m_Fragment;
		webgpu::DeferRetirement(*m_Context, serial, [vertex, fragment]() {
			if (vertex != nullptr) wgpuShaderModuleRelease(vertex);
			if (fragment != nullptr) wgpuShaderModuleRelease(fragment);
		});
	}

	RHIUniformHandle WebGPUShaderModule::ResolveUniform(const std::string& name)
	{
		for (size_t i = 0; i < m_Uniforms.size(); ++i)
			if (m_Uniforms[i].Name == name) return static_cast<int>(i);
		for (size_t i = 0; i < m_Resources.size(); ++i)
			if (m_Resources[i].Name == name) return 0x10000 + static_cast<int>(i);
		return -1;
	}

	std::string WebGPUShaderModule::GetTextureName(RHIUniformHandle handle) const
	{
		return handle >= 0x10000 && handle - 0x10000 < static_cast<int>(m_Resources.size())
			? m_Resources[handle - 0x10000].Name : std::string{};
	}

	int WebGPUShaderModule::ResolveAttribLocation(const std::string& name)
	{
		for (const auto& input : m_Stages[0].stageInputs)
			if (input.name == name) return input.location;
		return -1;
	}

	const char* WebGPUShaderModule::GetVertexEntry(bool offscreen) const
	{
		return offscreen && !m_Stages[0].wgslOffscreenEntryPoint.empty()
			? m_Stages[0].wgslOffscreenEntryPoint.c_str() : m_Stages[0].wgslEntryPoint.c_str();
	}

	const ShaderStageCompile& WebGPUShaderModule::GetStage(unsigned int visibility) const
	{
		return m_Stages[visibility == 1 ? 0 : 1];
	}
}
