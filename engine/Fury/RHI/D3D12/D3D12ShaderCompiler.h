#ifndef _FURY_RHI_D3D12_SHADER_COMPILER_H_
#define _FURY_RHI_D3D12_SHADER_COMPILER_H_

#include "Fury/RHI/D3D12/D3D12Dxc.h"

#include "SPIRV-Cross/spirv_hlsl.hpp"

namespace fury
{
	struct D3D12ShaderStageRequest
	{
		std::string shader;
		std::string stage;
		std::string permutation;
		std::string entryPoint;
		uint32_t shaderModel = 60;
		uint32_t registerSpace = 0;
		bool flipClipY = false;
		bool indirectRootConstant = false;
		bool pruneUnconsumedOutputs = false;
		std::vector<std::string> consumedOutputNames;
		std::vector<unsigned char> spirv;
	};

	struct D3D12ShaderStageOutput
	{
		std::string hlsl;
		std::vector<unsigned char> dxil;
	};

	void RemapD3d12HlslResourceBindings(spirv_cross::CompilerHLSL &compiler, spv::ExecutionModel stage,
		bool reserveRootConstant = false);

	std::string D3d12ShaderProfile(const std::string &stage, uint32_t shaderModel);

	bool CompileSpirvToD3d12(const D3D12ShaderStageRequest &request,
		D3D12ShaderStageOutput &out, std::string &error);
}

#endif
