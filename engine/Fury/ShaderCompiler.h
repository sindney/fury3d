#ifndef _FURY_SHADER_COMPILER_H_
#define _FURY_SHADER_COMPILER_H_

#include <cstdint>
#include <string>
#include <vector>

#include "Fury/Macros.h"

namespace fury
{
	struct WgslBinding
	{
		std::string name;

		// "uniform_buffer", "sampled_texture", "depth_texture", "sampler", ...
		std::string resourceType;

		std::string dimension;

		std::string sampledKind;

		std::string samplerType;

		std::string imageFormat;

		int group = -1;

		int binding = -1;

		// 1 = vertex, 2 = fragment.
		unsigned int stageVisibility = 0;

		bool comparison = false;

		uint64_t size = 0;

		uint64_t sizeNoPadding = 0;

		int arraySize = -1;
	};

	struct WgslSamplerPair
	{
		int textureGroup = -1;

		int textureBinding = -1;

		int samplerGroup = -1;

		int samplerBinding = -1;

		unsigned int stageVisibility = 0;
	};

	// One stage of a compiled shader module: MSL source + the reflection data
	// the Metal backend binds with. Loose GLSL uniforms arrive packed into a
	// single globals block (Slang's "globalParams"); textures/samplers/buffers
	// resolve by name at PSO reflection time (runtime), so only the globals
	// block's member map is needed here.
	struct ShaderStageCompile
	{
		std::string msl;

		std::string wgsl;

		std::string wgslEntryPoint = "main";

		std::string wgslOffscreenEntryPoint;

		unsigned int stageVisibility = 0;

		std::vector<WgslBinding> wgslBindings;

		std::vector<WgslSamplerPair> wgslSamplerPairs;

		std::vector<unsigned char> spirv;

		std::vector<unsigned char> dxil;

		std::vector<unsigned char> dxilOffscreen;

		std::string hlsl;

		std::string hlslOffscreen;

		// MSL argument name of the globals constant block ("globalParams");
		// empty when the stage has no loose uniforms.
		std::string globalsBlockName;

		// Byte size of the globals block (0 when absent).
		size_t globalsBlockSize = 0;

		// [[buffer(n)]] index of the globals block in the emitted MSL (the
		// SPIR-V binding); -1 when absent. Binds bypass PSO reflection maps:
		// the two stages' blocks share one argument name, which the merged
		// per-module maps cannot represent.
		int globalsBlockIndex = -1;

		struct Member
		{
			std::string name;

			size_t offset = 0;

			size_t size = 0;

			// CPU shadow initializer from the GLSL declaration; empty means zero.
			std::vector<unsigned char> defaultValue;
		};

		std::vector<Member> globals;

		struct StageInput
		{
			std::string name;

			int location = -1;
		};

		// Vertex stage only: name -> MSL attribute index for stage_in inputs.
		std::vector<StageInput> stageInputs;

		struct StorageBuffer
		{
			std::string name;

			int binding = -1;
		};

		std::vector<StorageBuffer> storageBuffers;
	};

	struct ShaderModuleCompile
	{
		bool ok = false;

		std::string error;

		ShaderStageCompile vertex;

		ShaderStageCompile fragment;

		ShaderStageCompile compute;

		std::vector<unsigned char> d3d12Reflection;
	};

	struct ShaderSourceDefault
	{
		std::string name;

		std::vector<unsigned char> bytes;
	};

	// Target-neutral front-end output for one stage: corrected Slang SPIR-V
	// plus generic SPIR-V member layout and parsed GLSL initializers.
	struct ShaderSpirvStage
	{
		std::vector<unsigned char> spirv;

		std::string globalsBlockName;

		int globalsBlockIndex = -1;

		size_t globalsBlockSize = 0;

		std::vector<ShaderStageCompile::Member> globals;

		std::vector<ShaderStageCompile::StageInput> stageInputs;

		std::vector<ShaderStageCompile::StorageBuffer> storageBuffers;

		std::vector<ShaderSourceDefault> sourceDefaults;
	};

	struct ShaderSpirvCompile
	{
		bool ok = false;

		std::string error;

		ShaderSpirvStage vertex;

		ShaderSpirvStage fragment;

		ShaderSpirvStage compute;
	};

	struct ShaderCompileInput
	{
		// Diagnostics identifier (shader name/path).
		std::string name;

		std::string sourcePath;

		// GLSL translation units as the engine assembles them (include
		// resolution happens inside Slang via searchPaths; the stage define
		// (VERTEX_SHADER / FRAGMENT_SHADER) is injected by the compiler).
		std::string vertexSource;

		std::string fragmentSource;

		std::string computeSource;

		// Search paths for #include resolution (engine shader dirs).
		std::vector<std::string> searchPaths;

		// JSON permutation defines, applied to both stages.
		std::vector<std::pair<std::string, std::string>> defines;

		bool emitMsl = true;

		bool emitWgsl = false;

		bool emitD3d12 = false;

		uint32_t d3d12ShaderModel = 60;
	};

	// Pluggable GLSL cross-compiler interface. Outputs include SPIR-V, MSL,
	// and reflection; the input's stage sources are the GLSL passthrough.
	class FURY_API IShaderCompiler
	{
	public:
		virtual ~IShaderCompiler() = default;
		virtual bool Compile(const ShaderCompileInput &in, ShaderModuleCompile &out) = 0;
	};

	FURY_API IShaderCompiler &GetShaderCompiler();

	// GLSL -> (Slang front-end) -> SPIR-V -> (SPIRV-Cross) -> MSL + reflection.
	// One compilation may run on any thread; calls are serialized internally.
	FURY_API bool CompileGlslToMSL(const ShaderCompileInput &in, ShaderModuleCompile &out);

	// GLSL -> corrected Slang SPIR-V 1.3 + generic SPIR-V layout and source defaults, without MSL.
	FURY_API bool CompileGlslToSpirv(const ShaderCompileInput &in, ShaderSpirvCompile &out);
}

#endif // _FURY_SHADER_COMPILER_H_
