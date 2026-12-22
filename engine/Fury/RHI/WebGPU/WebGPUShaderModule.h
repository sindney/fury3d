#ifndef _FURY_RHI_WEBGPU_SHADER_MODULE_H_
#define _FURY_RHI_WEBGPU_SHADER_MODULE_H_

#include <string>
#include <vector>

#include "Fury/RHI/RHIResources.h"
#include "Fury/RHI/WebGPU/WgpuCompat.h"
#include "Fury/ShaderCompiler.h"

namespace fury
{
	class WebGPUShaderModule final : public RHIShaderModule
	{
	public:
		struct UniformEntry
		{
			std::string Name;
			const ShaderStageCompile::Member* Vertex = nullptr;
			const ShaderStageCompile::Member* Fragment = nullptr;
		};

		WebGPUShaderModule(webgpu::WgpuContext& context, const ShaderModuleCompile& compiled,
			WGPUShaderModule vertex, WGPUShaderModule fragment);
		~WebGPUShaderModule() override;

		bool IsValid() const override { return m_Valid; }
		RHIUniformHandle ResolveUniform(const std::string& name) override;
		int ResolveAttribLocation(const std::string& name) override;
		uintptr_t GetNativeHandle() const override { return reinterpret_cast<uintptr_t>(m_Vertex); }

		WGPUShaderModule GetVertexModule() const { return m_Vertex; }
		WGPUShaderModule GetFragmentModule() const { return m_Fragment; }
		const char* GetVertexEntry(bool offscreen) const;
		const char* GetFragmentEntry() const { return m_Stages[1].wgslEntryPoint.c_str(); }
		const ShaderStageCompile& GetStage(unsigned int visibility) const;
		const std::vector<UniformEntry>& GetUniforms() const { return m_Uniforms; }
		std::string GetTextureName(RHIUniformHandle handle) const;

	private:
		struct ResourceEntry
		{
			std::string Name;
		};

		webgpu::WgpuContext* m_Context;
		WGPUShaderModule m_Vertex = nullptr;
		WGPUShaderModule m_Fragment = nullptr;
		ShaderStageCompile m_Stages[2];
		std::vector<UniformEntry> m_Uniforms;
		std::vector<ResourceEntry> m_Resources;
		bool m_Valid = false;
	};
}

#endif
