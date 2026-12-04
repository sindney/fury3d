#ifndef _FURY_SHADER_COMPILER_H_
#define _FURY_SHADER_COMPILER_H_

#include <string>
#include <vector>

#include "Fury/Macros.h"

namespace fury
{
	// One stage of a compiled shader module: MSL source + the reflection data
	// the Metal backend binds with. Loose GLSL uniforms arrive packed into a
	// single globals block (Slang's "globalParams"); textures/samplers/buffers
	// resolve by name at PSO reflection time (runtime), so only the globals
	// block's member map is needed here.
	struct ShaderStageCompile
	{
		std::string msl;

		std::vector<unsigned char> spirv;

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
	};

	struct ShaderCompileInput
	{
		// Diagnostics identifier (shader name/path).
		std::string name;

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
}

#endif // _FURY_SHADER_COMPILER_H_
