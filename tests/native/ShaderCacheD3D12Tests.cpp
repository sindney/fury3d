#include "Fury/DdcStore.h"
#include "Fury/Log.h"
#include "Fury/ShaderCache.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace fury
{
	// Link stub for uncalled runtime compile paths; Slang is not linked here.
	bool CompileGlslToMSL(const ShaderCompileInput &, ShaderModuleCompile &out)
	{
		out.error = "ShaderCacheD3D12Tests: unexpected CompileGlslToMSL call";
		return false;
	}
}

namespace
{
	using namespace fury;

	int failures = 0;

	void Check(bool condition, const char *expression)
	{
		if (condition)
			return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	std::vector<unsigned char> Bytes(const std::string &text)
	{
		return std::vector<unsigned char>(text.begin(), text.end());
	}

	std::vector<unsigned char> Bytes(std::initializer_list<int> values)
	{
		std::vector<unsigned char> out;
		for (int value : values)
			out.push_back(static_cast<unsigned char>(value));
		return out;
	}

	struct TargetCase
	{
		ShaderTarget target;
		const char *name;
	};

	const TargetCase kTargets[] = {
		{ ShaderTarget::OpenGL, "opengl" },
		{ ShaderTarget::Vulkan, "vulkan" },
		{ ShaderTarget::Metal, "metal" },
		{ ShaderTarget::WebGPU, "webgpu" },
		{ ShaderTarget::D3D12, "d3d12" },
	};

	void TestTargetNamesAndParsing()
	{
		std::set<std::string> names;
		for (const auto &entry : kTargets)
		{
			CHECK(std::string(ShaderTargetName(entry.target)) == entry.name);
			names.insert(ShaderTargetName(entry.target));
			ShaderTarget parsed = ShaderTarget::OpenGL;
			CHECK(ParseShaderTarget(entry.name, parsed));
			CHECK(parsed == entry.target);

			ShaderTarget untouched = ShaderTarget::Vulkan;
			CHECK(!ParseShaderTarget(std::string(entry.name) + " ", untouched));
			CHECK(untouched == ShaderTarget::Vulkan);
		}
		CHECK(names.size() == 5);

		ShaderTarget target = ShaderTarget::Metal;
		for (const char *name : { "", "D3D12", "d3d", "dxil", "dxil12", "vulkan,d3d12", "spirv", "D3D" })
		{
			ShaderTarget before = target;
			CHECK(!ParseShaderTarget(name, target));
			CHECK(target == before);
		}
		CHECK(ParseShaderTarget("metal", target) && target == ShaderTarget::Metal);
	}

	ShaderCompileInput MakeGraphicsInput()
	{
		ShaderCompileInput input;
		input.name = "TestGraphics.glsl";
		input.vertexSource = "#version 430 core\n#define VERTEX_SHADER\n";
		input.fragmentSource = "#version 430 core\n#define FRAGMENT_SHADER\n";
		input.defines = { { "SKINNED_MESH", "1" } };
		return input;
	}

	ShaderCompileInput MakeComputeInput()
	{
		ShaderCompileInput input;
		input.name = "TestCompute.glsl";
		input.computeSource = "#version 430 core\n#define COMPUTE_SHADER\n";
		input.defines = { { "INSTANCE_SSBO", "1" } };
		return input;
	}

	ShaderModuleCompile MakeCompiled()
	{
		ShaderModuleCompile compiled;
		compiled.ok = true;
		compiled.vertex.dxil = Bytes({ 0x44, 0x58, 0x42, 0x43, 1, 2, 3 });
		compiled.fragment.dxil = Bytes({ 0x44, 0x58, 0x42, 0x43, 4, 5, 6 });
		compiled.vertex.dxilOffscreen = Bytes({ 0x44, 0x58, 0x42, 0x43, 7, 8, 9, 10 });
		compiled.compute.dxil = Bytes({ 0x44, 0x58, 0x42, 0x43, 11, 12, 13 });
		compiled.d3d12Reflection = Bytes({ 0xD3, 0xD1, 0x12, 0x00, 0xFF, 0x01 });
		compiled.compute.msl = "COMPUTE_MSL_SENTINEL";
		compiled.vertex.msl = "VERT_MSL_SENTINEL";
		compiled.fragment.msl = "FRAG_MSL_SENTINEL";
		compiled.compute.wgsl = "COMPUTE_WGSL_SENTINEL";
		compiled.vertex.wgsl = "VERT_WGSL_SENTINEL";
		compiled.fragment.wgsl = "FRAG_WGSL_SENTINEL";
		compiled.compute.spirv = Bytes({ 0x03, 0x02, 0x23, 0x07, 0xAA, 0xBB });
		compiled.vertex.spirv = Bytes({ 0x03, 0x02, 0x23, 0x07, 0xCC, 0xDD });
		compiled.fragment.spirv = Bytes({ 0x03, 0x02, 0x23, 0x07, 0xEE, 0xFF });
		return compiled;
	}

	std::vector<std::string> Extensions(const std::vector<ShaderArtifact> &artifacts)
	{
		std::vector<std::string> out;
		for (const auto &artifact : artifacts)
			out.push_back(artifact.extension);
		return out;
	}

	bool HasBytes(const std::vector<ShaderArtifact> &artifacts, const std::vector<unsigned char> &needle)
	{
		for (const auto &artifact : artifacts)
			if (!needle.empty() && artifact.bytes == needle)
				return true;
		return false;
	}

	void TestArtifactShapes()
	{
		const auto graphicsInput = MakeGraphicsInput();
		const auto computeInput = MakeComputeInput();
		const auto compiled = MakeCompiled();

		std::set<std::string> keys;
		for (const auto &entry : kTargets)
		{
			const std::string key = MakeShaderDdcKey(graphicsInput, entry.target);
			CHECK(!key.empty());
			keys.insert(key);
		}
		CHECK(keys.size() == 5);
		CHECK(MakeShaderDdcKey(computeInput, ShaderTarget::D3D12) !=
			MakeShaderDdcKey(graphicsInput, ShaderTarget::D3D12));

		const auto oglComp = MakeShaderArtifacts(computeInput, compiled, ShaderTarget::OpenGL);
		CHECK(Extensions(oglComp) == std::vector<std::string>({ ".comp.glsl", ".refl" }));
		const auto vkComp = MakeShaderArtifacts(computeInput, compiled, ShaderTarget::Vulkan);
		CHECK(Extensions(vkComp) == std::vector<std::string>({ ".comp.spv", ".refl" }));
		const auto mtlComp = MakeShaderArtifacts(computeInput, compiled, ShaderTarget::Metal);
		CHECK(Extensions(mtlComp) == std::vector<std::string>({ ".comp.metal", ".refl" }));
		CHECK(mtlComp[0].bytes == Bytes("COMPUTE_MSL_SENTINEL"));
		CHECK(MakeShaderArtifacts(computeInput, compiled, ShaderTarget::WebGPU).empty());

		const auto d3dComp = MakeShaderArtifacts(computeInput, compiled, ShaderTarget::D3D12);
		CHECK(Extensions(d3dComp) == std::vector<std::string>({ ".comp.dxil", ".refl" }));
		if (d3dComp.size() == 2)
		{
			CHECK(d3dComp[0].bytes == compiled.compute.dxil);
			CHECK(d3dComp[1].bytes == compiled.d3d12Reflection);
			CHECK(d3dComp[0].key == MakeShaderDdcKey(computeInput, ShaderTarget::D3D12));
			CHECK(d3dComp[0].key == d3dComp[1].key);
		}
		CHECK(!HasBytes(d3dComp, Bytes("COMPUTE_MSL_SENTINEL")));
		CHECK(!HasBytes(d3dComp, compiled.compute.spirv));

		const auto oglGfx = MakeShaderArtifacts(graphicsInput, compiled, ShaderTarget::OpenGL);
		CHECK(Extensions(oglGfx) == std::vector<std::string>({ ".vert.glsl", ".frag.glsl", ".refl" }));
		CHECK(oglGfx[0].bytes == Bytes(graphicsInput.vertexSource));
		CHECK(oglGfx[1].bytes == Bytes(graphicsInput.fragmentSource));

		const auto vkGfx = MakeShaderArtifacts(graphicsInput, compiled, ShaderTarget::Vulkan);
		CHECK(Extensions(vkGfx) == std::vector<std::string>({ ".vert.spv", ".frag.spv", ".refl" }));

		const auto mtlGfx = MakeShaderArtifacts(graphicsInput, compiled, ShaderTarget::Metal);
		CHECK(Extensions(mtlGfx) == std::vector<std::string>({ ".vert.metal", ".frag.metal", ".refl" }));
		CHECK(mtlGfx[0].bytes == Bytes("VERT_MSL_SENTINEL"));
		CHECK(mtlGfx[1].bytes == Bytes("FRAG_MSL_SENTINEL"));

		const auto wgpuGfx = MakeShaderArtifacts(graphicsInput, compiled, ShaderTarget::WebGPU);
		CHECK(Extensions(wgpuGfx) == std::vector<std::string>({ ".vert.wgsl", ".frag.wgsl", ".refl" }));
		CHECK(wgpuGfx[0].bytes == Bytes("VERT_WGSL_SENTINEL"));
		CHECK(wgpuGfx[1].bytes == Bytes("FRAG_WGSL_SENTINEL"));

		ShaderModuleCompile noOffscreen = compiled;
		noOffscreen.vertex.dxilOffscreen.clear();
		const auto d3dGfxPlain = MakeShaderArtifacts(graphicsInput, noOffscreen, ShaderTarget::D3D12);
		CHECK(Extensions(d3dGfxPlain) == std::vector<std::string>({ ".vert.dxil", ".frag.dxil", ".refl" }));

		const auto d3dGfx = MakeShaderArtifacts(graphicsInput, compiled, ShaderTarget::D3D12);
		CHECK(Extensions(d3dGfx) == std::vector<std::string>({
			".vert.dxil", ".frag.dxil", ".vert.offscreen.dxil", ".refl" }));
		if (d3dGfx.size() == 4)
		{
			CHECK(d3dGfx[0].bytes == compiled.vertex.dxil);
			CHECK(d3dGfx[1].bytes == compiled.fragment.dxil);
			CHECK(d3dGfx[2].bytes == compiled.vertex.dxilOffscreen);
			CHECK(d3dGfx[3].bytes == compiled.d3d12Reflection);
			for (const auto &artifact : d3dGfx)
				CHECK(artifact.key == MakeShaderDdcKey(graphicsInput, ShaderTarget::D3D12));
		}
		CHECK(!HasBytes(d3dGfx, Bytes("VERT_MSL_SENTINEL")));
		CHECK(!HasBytes(d3dGfx, Bytes("FRAG_MSL_SENTINEL")));
		CHECK(!HasBytes(d3dGfx, Bytes("VERT_WGSL_SENTINEL")));
		CHECK(!HasBytes(d3dGfx, compiled.vertex.spirv));
		CHECK(!HasBytes(d3dGfx, compiled.fragment.spirv));
		CHECK(!HasBytes(d3dGfx, Bytes(graphicsInput.vertexSource)));
	}

	void ExpectLoadMatches(const DdcStore &ddc, const std::vector<ShaderArtifact> &stored,
		ShaderTarget target, bool compute)
	{
		const std::string key = stored.empty() ? std::string() : stored[0].key;
		std::vector<ShaderArtifact> loaded;
		CHECK(LoadShaderArtifacts(ddc, key, target, loaded, compute));
		CHECK(loaded.size() == stored.size());
		if (loaded.size() == stored.size())
		{
			for (size_t i = 0; i < loaded.size(); ++i)
			{
				CHECK(loaded[i].key == stored[i].key);
				CHECK(loaded[i].extension == stored[i].extension);
				CHECK(loaded[i].bytes == stored[i].bytes);
			}
		}
	}

	void TestDdcRoundTripsAndNonFallthrough(const std::filesystem::path &root)
	{
		DdcStore ddc(root.string());
		std::string error;
		const auto graphicsInput = MakeGraphicsInput();
		const auto computeInput = MakeComputeInput();
		const auto compiled = MakeCompiled();

		struct RoundTrip
		{
			ShaderCompileInput input;
			ShaderTarget target;
			bool compute;
			ShaderModuleCompile compiled;
		};
		ShaderModuleCompile noOffscreen = compiled;
		noOffscreen.vertex.dxilOffscreen.clear();
		const RoundTrip cases[] = {
			{ computeInput, ShaderTarget::OpenGL, true, compiled },
			{ computeInput, ShaderTarget::Vulkan, true, compiled },
			{ computeInput, ShaderTarget::Metal, true, compiled },
			{ computeInput, ShaderTarget::D3D12, true, compiled },
			{ graphicsInput, ShaderTarget::OpenGL, false, compiled },
			{ graphicsInput, ShaderTarget::Vulkan, false, compiled },
			{ graphicsInput, ShaderTarget::Metal, false, compiled },
			{ graphicsInput, ShaderTarget::WebGPU, false, compiled },
			{ graphicsInput, ShaderTarget::D3D12, false, noOffscreen },
			{ graphicsInput, ShaderTarget::D3D12, false, compiled },
		};
		for (const auto &item : cases)
		{
			const auto artifacts = MakeShaderArtifacts(item.input, item.compiled, item.target);
			CHECK(StoreShaderArtifacts(ddc, artifacts, error));
			ExpectLoadMatches(ddc, artifacts, item.target, item.compute);
		}

		// Metal/Vulkan-only entries on disk must never satisfy a D3D12 load, or vice versa.
		for (const auto &sourceTarget : { ShaderTarget::Metal, ShaderTarget::Vulkan, ShaderTarget::OpenGL })
		{
			const auto compArtifacts = MakeShaderArtifacts(computeInput, compiled, sourceTarget);
			CHECK(StoreShaderArtifacts(ddc, compArtifacts, error));
			std::vector<ShaderArtifact> loaded;
			CHECK(!LoadShaderArtifacts(ddc, compArtifacts[0].key, ShaderTarget::D3D12, loaded, true));
			CHECK(loaded.empty());

			const auto gfxArtifacts = MakeShaderArtifacts(graphicsInput, compiled, sourceTarget);
			CHECK(StoreShaderArtifacts(ddc, gfxArtifacts, error));
			CHECK(!LoadShaderArtifacts(ddc, gfxArtifacts[0].key, ShaderTarget::D3D12, loaded, false));
			CHECK(loaded.empty());
		}

		const auto d3dComp = MakeShaderArtifacts(computeInput, compiled, ShaderTarget::D3D12);
		std::vector<ShaderArtifact> loaded;
		CHECK(!LoadShaderArtifacts(ddc, d3dComp[0].key, ShaderTarget::Metal, loaded, true));
		CHECK(!LoadShaderArtifacts(ddc, d3dComp[0].key, ShaderTarget::Vulkan, loaded, true));
		CHECK(!LoadShaderArtifacts(ddc, d3dComp[0].key, ShaderTarget::OpenGL, loaded, true));
		CHECK(!LoadShaderArtifacts(ddc, d3dComp[0].key, ShaderTarget::D3D12, loaded, false));

		const auto d3dGfx = MakeShaderArtifacts(graphicsInput, compiled, ShaderTarget::D3D12);
		CHECK(!LoadShaderArtifacts(ddc, d3dGfx[0].key, ShaderTarget::Metal, loaded, false));
		CHECK(!LoadShaderArtifacts(ddc, d3dGfx[0].key, ShaderTarget::Vulkan, loaded, false));
		CHECK(!LoadShaderArtifacts(ddc, d3dGfx[0].key, ShaderTarget::D3D12, loaded, true));
	}
}

int main()
{
	Log<0>::Initialize(LogLevel::EROR, nullptr, false, LogFormatter{}, false);
	const auto stamp = std::chrono::high_resolution_clock::now().time_since_epoch().count();
	const auto root = std::filesystem::temp_directory_path() /
		("fury_shadercache_d3d12_tests_" + std::to_string(stamp));

	TestTargetNamesAndParsing();
	TestArtifactShapes();
	TestDdcRoundTripsAndNonFallthrough(root);

	Log<0>::Instance().reset();
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	if (failures != 0)
	{
		std::cerr << failures << " shader cache D3D12 checks failed" << std::endl;
		return 1;
	}
	std::cout << "Shader cache D3D12 tests passed" << std::endl;
	return 0;
}
