#ifndef _FURY_WGSL_COMPILER_H_
#define _FURY_WGSL_COMPILER_H_

#include <cstdint>
#include <string>

#include "Fury/Macros.h"
#include "Fury/ShaderCompiler.h"

namespace fury
{
	// WebGPU basic-renderer binding layout: vertex group 0, fragment group 1,
	// globals UBO at binding 0, then sampled textures and separated samplers.
	constexpr uint32_t WgslBindingSchemaVersion = 1;
	constexpr uint32_t WgslMaxSampledTexturesPerStage = 16;
	constexpr uint32_t WgslMaxSamplersPerStage = 16;
	constexpr uint64_t WgslMaxUniformBufferSize = 65536;

	FURY_API const char *WgslCompilerRevision();

	FURY_API bool IsWgslCompilerAvailable();

	// Lowers corrected SPIR-V 1.3 through Tint, assigns deterministic bindings
	// in stageGroup, and fills WGSL text and resource/sampler-pair reflection.
	FURY_API bool CompileSpirvToWgsl(const char *shaderName, const char *stageName,
		uint32_t stageGroup, unsigned int stageVisibility, ShaderStageCompile &stage,
		std::string &error);

	FURY_API bool ValidateWgslStageMetadata(const ShaderStageCompile &stage, std::string &error);
	FURY_API bool RunWgslNegativeTests(std::string &error);
}

#endif // _FURY_WGSL_COMPILER_H_
