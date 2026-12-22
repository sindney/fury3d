#ifndef _FURY_RHI_WEBGPU_GRAPHICS_PIPELINE_H_
#define _FURY_RHI_WEBGPU_GRAPHICS_PIPELINE_H_

#include "Fury/RHI/RHIResources.h"
#include "Fury/RHI/WebGPU/WebGPUShaderModule.h"

namespace fury
{
	class WebGPUGraphicsPipeline final : public RHIGraphicsPipeline
	{
	public:
		WebGPUGraphicsPipeline(const RHIGraphicsPipelineDesc& desc, const RHIShaderModuleRef& shaders)
			: m_Desc(desc), m_Shaders(shaders) {}
		const RHIGraphicsPipelineDesc& GetDesc() const override { return m_Desc; }
		RHIShaderModuleRef GetShaders() const override { return m_Shaders; }

	private:
		RHIGraphicsPipelineDesc m_Desc;
		RHIShaderModuleRef m_Shaders;
	};
}

#endif
