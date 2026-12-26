#include "Fury/AssetBackend.h"
#include "Fury/DdcStore.h"
#include "Fury/HashUtil.h"
#include "Fury/Log.h"
#include "Fury/PakFile.h"
#include "Fury/ShaderCache.h"
#include "Fury/RHI/D3D12/D3D12ShaderReflection.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <rapidjson/document.h>

#ifndef FURY_SHADERCACHE_TEST_HOST
#define FURY_SHADERCACHE_TEST_HOST 0
#endif

#if PLATFORM_WINDOWS
#include <windows.h>
#endif

#if FURY_SHADERCACHE_TEST_HOST
#include "Fury/RHI/D3D12/D3D12Dxc.h"
#endif

#if !FURY_SHADERCACHE_TEST_HOST
namespace fury
{
	std::atomic<int> g_CompileGlslCalls{ 0 };

	// Compilerless packaged link: any invocation is a test failure.
	bool CompileGlslToMSL(const ShaderCompileInput &, ShaderModuleCompile &out)
	{
		g_CompileGlslCalls.fetch_add(1);
		out.error = "packaged runtime invoked CompileGlslToMSL";
		return false;
	}
}
#endif

namespace
{
	using namespace fury;

	int failures = 0;

	void Check(bool condition, const char *expression, int line)
	{
		if (condition)
			return;
		std::cerr << "FAILED (line " << line << "): " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression, __LINE__)

	std::atomic<int> g_CompileFnCalls{ 0 };

	bool RejectingCompileFn(const ShaderCompileInput &, ShaderModuleCompile &out)
	{
		g_CompileFnCalls.fetch_add(1);
		out.error = "unexpected compiler invocation";
		return false;
	}

#if FURY_SHADERCACHE_TEST_HOST
	bool CountingHostCompile(const ShaderCompileInput &in, ShaderModuleCompile &out)
	{
		g_CompileFnCalls.fetch_add(1);
		return CompileGlslToMSL(in, out);
	}
#endif

	bool WriteFileBytes(const std::string &path, const std::vector<unsigned char> &bytes)
	{
		std::filesystem::create_directories(std::filesystem::path(path).parent_path());
		std::ofstream stream(path, std::ios::binary | std::ios::trunc);
		if (!stream)
			return false;
		if (!bytes.empty())
			stream.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		return static_cast<bool>(stream);
	}

	bool WriteFileText(const std::string &path, const std::string &text)
	{
		return WriteFileBytes(path, std::vector<unsigned char>(text.begin(), text.end()));
	}

	bool IsDxbc(const std::vector<unsigned char> &bytes)
	{
		return bytes.size() >= 32 && std::memcmp(bytes.data(), "DXBC", 4) == 0;
	}

	const char *kGfxBody = R"GLSL(#version 430 core
#if defined(VERTEX_SHADER)
#include "TestLitCommon.glsl"
layout(location = 0) in vec3 inPos;
layout(location = 0) out vec3 vColor;
void main() { vColor = vec3(uExposure); gl_Position = vec4(inPos, 1.0); }
#else
layout(location = 0) in vec3 vColor;
layout(location = 0) out vec4 fragColor;
void main() { fragColor = vec4(vColor, 1.0); }
#endif
)GLSL";

	const char *kCompBody = R"GLSL(#version 430 core
layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;
layout(std430, binding = 0) buffer Data { float values[]; } data;
void main() { data.values[gl_GlobalInvocationID.x] *= 2.0; }
)GLSL";

	const char *kTextureSettings = "v1|target=legacy|format=rgba8|srgb=0|ktx=4.3";
	const unsigned char kTextureRaw[] = { 0x58, 0x54, 0x45, 0x58, 9, 8, 7, 6, 5 };

	std::vector<unsigned char> TextureBytes()
	{
		return std::vector<unsigned char>(kTextureRaw, kTextureRaw + sizeof(kTextureRaw));
	}

	bool LoadGfxInput(const std::string &srcDir, const std::string &name, ShaderCompileInput &out)
	{
		std::string resolved, error;
		if (!LoadShaderSource(srcDir + "/TestLit.glsl", resolved, error))
		{
			std::cerr << "LoadShaderSource failed: " << error << std::endl;
			return false;
		}
		out = BuildShaderCompileInput(name, resolved, { "SKINNED_MESH=1" }, false, false);
		out.sourcePath = srcDir + "/TestLit.glsl";
		out.emitD3d12 = true;
		out.d3d12ShaderModel = 60;
		return true;
	}

	ShaderCompileInput MakeCompInput(const std::string &name)
	{
		ShaderCompileInput input = BuildComputeShaderCompileInput(name, kCompBody, {}, false, false);
		input.sourcePath = "Resource/Shader/FixtureComp.glsl";
		input.emitD3d12 = true;
		return input;
	}

	void WriteU32(std::ostream &os, uint32_t value)
	{
		os.write(reinterpret_cast<const char *>(&value), 4);
	}

	bool ReadU32(std::istream &is, uint32_t &value)
	{
		is.read(reinterpret_cast<char *>(&value), 4);
		return static_cast<bool>(is);
	}

	void WriteStr(std::ostream &os, const std::string &value)
	{
		WriteU32(os, static_cast<uint32_t>(value.size()));
		os.write(value.data(), value.size());
	}

	bool ReadStr(std::istream &is, std::string &value)
	{
		uint32_t size = 0;
		if (!ReadU32(is, size) || size > 64 * 1024 * 1024)
			return false;
		value.resize(size);
		if (size != 0)
			is.read(value.data(), size);
		return static_cast<bool>(is);
	}

	void WriteManifestEntry(std::ostream &os, const std::string &id, const ShaderCompileInput &input)
	{
		WriteStr(os, id);
		WriteStr(os, input.name);
		WriteStr(os, input.vertexSource);
		WriteStr(os, input.fragmentSource);
		WriteStr(os, input.computeSource);
		WriteU32(os, input.d3d12ShaderModel);
		WriteU32(os, static_cast<uint32_t>(input.defines.size()));
		for (const auto &d : input.defines)
		{
			WriteStr(os, d.first);
			WriteStr(os, d.second);
		}
		WriteU32(os, static_cast<uint32_t>(input.searchPaths.size()));
		for (const auto &p : input.searchPaths)
			WriteStr(os, p);
		WriteStr(os, MakeShaderDdcKey(input, ShaderTarget::D3D12));
	}

	struct ManifestEntry
	{
		std::string id;
		ShaderCompileInput input;
		std::string key;
	};

	bool ReadManifestEntry(std::istream &is, ManifestEntry &entry)
	{
		uint32_t sm = 0, count = 0;
		std::string item;
		if (!ReadStr(is, entry.id) || !ReadStr(is, entry.input.name)
			|| !ReadStr(is, entry.input.vertexSource) || !ReadStr(is, entry.input.fragmentSource)
			|| !ReadStr(is, entry.input.computeSource) || !ReadU32(is, sm))
			return false;
		entry.input.d3d12ShaderModel = sm;
		entry.input.emitD3d12 = true;
		if (!ReadU32(is, count) || count > 4096)
			return false;
		for (uint32_t i = 0; i < count; ++i)
		{
			std::string a, b;
			if (!ReadStr(is, a) || !ReadStr(is, b))
				return false;
			entry.input.defines.emplace_back(a, b);
		}
		if (!ReadU32(is, count) || count > 4096)
			return false;
		for (uint32_t i = 0; i < count; ++i)
		{
			if (!ReadStr(is, item))
				return false;
			entry.input.searchPaths.push_back(item);
		}
		return ReadStr(is, entry.key);
	}

	bool WriteManifest(const std::string &path, const std::vector<std::pair<std::string, ShaderCompileInput>> &items)
	{
		std::ofstream os(path, std::ios::binary | std::ios::trunc);
		if (!os)
			return false;
		WriteU32(os, static_cast<uint32_t>(items.size()));
		for (const auto &item : items)
			WriteManifestEntry(os, item.first, item.second);
		const std::string texKey = DdcStore::MakeKey("TEX_", kTextureSettings, HashUtil::Sha1Hex("texbytes"));
		WriteStr(os, texKey);
		WriteU32(os, static_cast<uint32_t>(TextureBytes().size()));
		const auto tex = TextureBytes();
		os.write(reinterpret_cast<const char *>(tex.data()), tex.size());
		return static_cast<bool>(os);
	}

	bool ReadManifest(const std::string &path, std::vector<ManifestEntry> &entries,
		std::string &texKey, std::vector<unsigned char> &texBytes)
	{
		std::ifstream is(path, std::ios::binary);
		uint32_t count = 0;
		if (!is || !ReadU32(is, count) || count == 0 || count > 64)
			return false;
		for (uint32_t i = 0; i < count; ++i)
		{
			ManifestEntry entry;
			if (!ReadManifestEntry(is, entry))
				return false;
			entries.push_back(entry);
		}
		if (!ReadStr(is, texKey))
			return false;
		uint32_t texSize = 0;
		if (!ReadU32(is, texSize) || texSize == 0 || texSize > 1024 * 1024)
			return false;
		texBytes.resize(texSize);
		is.read(reinterpret_cast<char *>(texBytes.data()), texSize);
		return static_cast<bool>(is);
	}

	const ManifestEntry *FindEntry(const std::vector<ManifestEntry> &entries, const std::string &id)
	{
		for (const auto &entry : entries)
			if (entry.id == id)
				return &entry;
		return nullptr;
	}

	std::string PakKeyFor(const DdcStore &ddc, const std::string &key, const std::string &ext)
	{
		ShaderArtifact artifact{ key, ext, {} };
		return ShaderArtifactPakKey(artifact, ddc);
	}

	bool ArtifactPakBytes(const DdcStore &ddc, const std::string &key, const std::string &ext,
		std::vector<unsigned char> &bytes)
	{
		return AssetBackend::ReadPackedBytes(PakKeyFor(ddc, key, ext), bytes) && !bytes.empty();
	}

	bool SidecarHasDefault(const std::vector<unsigned char> &reflBytes, const std::string &memberName,
		float expected, std::string &detail)
	{
		D3D12ShaderSidecar sidecar;
		std::string error;
		detail.clear();
		if (!DeserializeD3D12Sidecar(reflBytes, sidecar, error))
		{
			detail = "deserialize failed: " + error;
			return false;
		}
		for (const auto &stage : sidecar.stages)
		{
			if (!detail.empty()) detail += ",";
			detail += stage.profile;
		}
		for (const auto &stage : sidecar.stages)
		{
			for (const auto &res : stage.resources)
			{
				if (!res.isGlobals)
					continue;
				for (const auto &m : res.members)
				{
					if (m.logicalName != memberName && m.name != memberName)
						continue;
					if (m.defaultBytes.size() != 4)
						return false;
					float value = 0.0f;
					std::memcpy(&value, m.defaultBytes.data(), 4);
					return value == expected;
				}
			}
		}
		// Record what globals members exist for diagnostics on failure.
		for (const auto &stage : sidecar.stages)
			for (const auto &res : stage.resources)
				if (res.isGlobals)
					for (const auto &m : res.members)
						detail += " [member " + m.name + "/" + m.logicalName + "]";
		return false;
	}

	bool ExpectCookPackageHint(const std::string &error, const char *artifactNeedle)
	{
		return error.find("cook") != std::string::npos
			&& error.find("package") != std::string::npos
			&& error.find("--rhi=d3d12") != std::string::npos
			&& (artifactNeedle == nullptr || error.find(artifactNeedle) != std::string::npos);
	}

#if PLATFORM_WINDOWS
	bool NoCompilerModulesLoaded()
	{
		return GetModuleHandleA("dxcompiler.dll") == nullptr
			&& GetModuleHandleA("dxil.dll") == nullptr
			&& GetModuleHandleA("slang.dll") == nullptr
			&& GetModuleHandleA("slang-compiler.dll") == nullptr;
	}
#endif

#if FURY_SHADERCACHE_TEST_HOST

	bool TestDdcIdentityAndTextureIsolation(const std::string &ddcRoot)
	{
		CHECK(FURY_SHADER_DDC_MASTER_VERSION == 5);
		DdcStore ddc(ddcRoot);
		ShaderCompileInput input;
		input.name = "Identity.glsl";
		input.vertexSource = "#version 430 core\nvoid main(){}\n";
		input.fragmentSource = "#version 430 core\nvoid main(){}\n";
		input.d3d12ShaderModel = 60;

		const std::string settings = MakeShaderDdcSettings(input, ShaderTarget::D3D12);
		CHECK(settings.find("backend=d3d12") != std::string::npos);
		CHECK(settings.find("|dxc=v1.10.2611") != std::string::npos);
		CHECK(settings.find("|sm=60") != std::string::npos);
		CHECK(settings.find("|reflSchema=" + std::to_string(kD3D12ReflectionSchemaVersion)) != std::string::npos);
		CHECK(settings.find("|bindingSchema=" + std::to_string(kD3D12BindingSchemaVersion)) != std::string::npos);
		CHECK(settings.find("|master=5") != std::string::npos);

		// Master 4 -> 5 key transition, and targeted DXC/model sensitivity.
		const std::string keyV5 = MakeShaderDdcKey(input, ShaderTarget::D3D12);
		const std::string keyV4 = DdcStore::MakeKey("SHADER_",
			MakeShaderDdcSettings(input, ShaderTarget::D3D12, 4),
			HashUtil::Sha1Hex(input.vertexSource + '\0' + input.fragmentSource));
		CHECK(keyV4 != keyV5);
		const std::string fakeDxcSettings = MakeShaderDdcSettings(input, ShaderTarget::D3D12, 5, "v0.0.test-dxc");
		CHECK(fakeDxcSettings != MakeShaderDdcSettings(input, ShaderTarget::D3D12));

		for (ShaderTarget target : { ShaderTarget::OpenGL, ShaderTarget::Vulkan, ShaderTarget::Metal, ShaderTarget::WebGPU })
		{
			CHECK(MakeShaderDdcSettings(input, target, 5, "dxcA") == MakeShaderDdcSettings(input, target, 5, "dxcB"));
			input.d3d12ShaderModel = 66;
			const std::string k66 = MakeShaderDdcKey(input, target);
			input.d3d12ShaderModel = 60;
			CHECK(k66 == MakeShaderDdcKey(input, target));
		}
		input.d3d12ShaderModel = 66;
		CHECK(MakeShaderDdcKey(input, ShaderTarget::D3D12) != keyV5);
		input.d3d12ShaderModel = 60;

		// Pre-populate a TEX_ entry; it must remain untouched and a hit after recooks.
		const std::string texKey = DdcStore::MakeKey("TEX_", kTextureSettings, HashUtil::Sha1Hex("texbytes"));
		const auto tex = TextureBytes();
		CHECK(WriteFileBytes(ddc.PathForKey(texKey, ".ktx2"), tex));
		CHECK(ddc.Has(texKey, ".ktx2") && ddc.Lookup(texKey, ".ktx2") == ddc.PathForKey(texKey, ".ktx2"));
		return true;
	}

	bool TestColdWarmAndTargetedInvalidation(const std::string &srcDir, const std::string &ddcRoot)
	{
		DdcStore ddc(ddcRoot);
		ShaderCompileInput gfx;
		if (!LoadGfxInput(srcDir, "TestLit.glsl", gfx))
			return false;

		D3d12ShaderCacheOptions options;
		options.ddcRoot = ddcRoot;
		options.packagedMode = 0;
		options.compileFn = &CountingHostCompile;
		g_CompileFnCalls.store(0);

		ShaderModuleCompile cold, warm;
		bool cacheHit = true;
		std::string error;
		CHECK(CompileOrLoadD3d12Shader(gfx, cold, &cacheHit, error, options));
		CHECK(!cacheHit && g_CompileFnCalls.load() == 1);
		CHECK(IsDxbc(cold.vertex.dxil) && IsDxbc(cold.fragment.dxil) && IsDxbc(cold.vertex.dxilOffscreen));
		CHECK(ValidateD3d12Dxil(cold.vertex.dxil, gfx.name, "vertex", "base", "vs_6_0", error));
		CHECK(ValidateD3d12Dxil(cold.vertex.dxilOffscreen, gfx.name, "vertex", "offscreen", "vs_6_0", error));
		CHECK(ValidateD3d12Dxil(cold.fragment.dxil, gfx.name, "fragment", "base", "ps_6_0", error));

		std::string summary;
		CHECK(SidecarHasDefault(cold.d3d12Reflection, "uExposure", 1.5f, summary));
		std::cout << "[host] cold sidecar summary: " << summary << std::endl;
		CHECK(summary.find("vs_6_0") != std::string::npos && summary.find("ps_6_0") != std::string::npos);

		CHECK(CompileOrLoadD3d12Shader(gfx, warm, &cacheHit, error, options));
		CHECK(cacheHit && g_CompileFnCalls.load() == 1);
		CHECK(warm.vertex.dxil == cold.vertex.dxil && warm.vertex.dxilOffscreen == cold.vertex.dxilOffscreen
			&& warm.fragment.dxil == cold.fragment.dxil && warm.d3d12Reflection == cold.d3d12Reflection);

		// SM6.6 variant gets its own key and does not invalidate SM6.0.
		ShaderCompileInput gfx66 = gfx;
		gfx66.d3d12ShaderModel = 66;
		ShaderModuleCompile compiled66;
		CHECK(CompileOrLoadD3d12Shader(gfx66, compiled66, &cacheHit, error, options));
		CHECK(!cacheHit && g_CompileFnCalls.load() == 2);
		std::string summary66;
		CHECK(SidecarHasDefault(compiled66.d3d12Reflection, "uExposure", 1.5f, summary66));
		CHECK(summary66.find("vs_6_6") != std::string::npos);

		// Stale schema version on SM6.0 forces recook only for SM6.0.
		const std::string badJson = "{\"version\":999}";
		CHECK(WriteFileBytes(ddc.PathForKey(MakeShaderDdcKey(gfx, ShaderTarget::D3D12), ".refl"),
			std::vector<unsigned char>(badJson.begin(), badJson.end())));
		ShaderModuleCompile repaired;
		CHECK(CompileOrLoadD3d12Shader(gfx, repaired, &cacheHit, error, options));
		CHECK(!cacheHit && g_CompileFnCalls.load() == 3 && repaired.d3d12Reflection == cold.d3d12Reflection);

		// Binding schema mismatch in stored .refl also invalidates only that entry.
		std::string schemaMismatch(repaired.d3d12Reflection.begin(), repaired.d3d12Reflection.end());
		const std::string bsNeedle = "\"bindingSchema\":";
		size_t bsPos = schemaMismatch.find(bsNeedle);
		CHECK(bsPos != std::string::npos);
		if (bsPos != std::string::npos)
		{
			bsPos += bsNeedle.size();
			schemaMismatch.replace(bsPos, 1, "9");
			CHECK(WriteFileBytes(ddc.PathForKey(MakeShaderDdcKey(gfx, ShaderTarget::D3D12), ".refl"),
				std::vector<unsigned char>(schemaMismatch.begin(), schemaMismatch.end())));
		}
		CHECK(CompileOrLoadD3d12Shader(gfx, repaired, &cacheHit, error, options));
		CHECK(!cacheHit && g_CompileFnCalls.load() == 4);

		CHECK(CompileOrLoadD3d12Shader(gfx66, compiled66, &cacheHit, error, options));
		CHECK(cacheHit && g_CompileFnCalls.load() == 4);

		// Compute path.
		ShaderCompileInput comp = MakeCompInput("TestComp.glsl");
		ShaderModuleCompile compOut;
		CHECK(CompileOrLoadD3d12Shader(comp, compOut, &cacheHit, error, options));
		CHECK(!cacheHit && g_CompileFnCalls.load() == 5);
		CHECK(IsDxbc(compOut.compute.dxil) && compOut.vertex.dxil.empty() && compOut.fragment.dxil.empty());
		CHECK(ValidateD3d12Dxil(compOut.compute.dxil, comp.name, "compute", "base", "cs_6_0", error));
		D3D12ShaderSidecar compSidecar;
		CHECK(DeserializeD3D12Sidecar(compOut.d3d12Reflection, compSidecar, error));
		CHECK(compSidecar.stages.size() == 1 && compSidecar.stages[0].profile == "cs_6_0");
		CHECK(CompileOrLoadD3d12Shader(comp, compOut, &cacheHit, error, options));
		CHECK(cacheHit && g_CompileFnCalls.load() == 5);

		// Texture entry is still intact and a hit after all shader recooks.
		const std::string texKey = DdcStore::MakeKey("TEX_", kTextureSettings, HashUtil::Sha1Hex("texbytes"));
		CHECK(ddc.Has(texKey, ".ktx2"));
		return true;
	}

	bool TestSourceEditRecook(const std::string &srcDir, const std::string &ddcRoot)
	{
		const std::string subDdc = ddcRoot + "-edit";
		CHECK(WriteFileText(srcDir + "/TestLitCommon.glsl", "uniform float uExposure = 1.5;\n"));
		CHECK(WriteFileText(srcDir + "/TestLit.glsl", kGfxBody));

		D3d12ShaderCacheOptions options;
		options.ddcRoot = subDdc;
		options.packagedMode = 0;
		options.compileFn = &CountingHostCompile;
		g_CompileFnCalls.store(0);

		ShaderCompileInput input1;
		CHECK(LoadGfxInput(srcDir, "Editable.glsl", input1));
		const std::string key1 = MakeShaderDdcKey(input1, ShaderTarget::D3D12);
		ShaderModuleCompile out1, warm;
		bool cacheHit = false;
		std::string error;
		CHECK(CompileOrLoadD3d12Shader(input1, out1, &cacheHit, error, options));
		CHECK(!cacheHit && g_CompileFnCalls.load() == 1);
		std::string detail;
		CHECK(SidecarHasDefault(out1.d3d12Reflection, "uExposure", 1.5f, detail));
		if (!out1.d3d12Reflection.empty()) std::cout << "[host] edit1 detail: " << detail << std::endl;

		CHECK(CompileOrLoadD3d12Shader(input1, warm, &cacheHit, error, options));
		CHECK(cacheHit && g_CompileFnCalls.load() == 1);

		// Include edit on disk recooks through the resolved source hash.
		CHECK(WriteFileText(srcDir + "/TestLitCommon.glsl", "uniform float uExposure = 4.25;\n"));
		ShaderCompileInput input2;
		CHECK(LoadGfxInput(srcDir, "Editable.glsl", input2));
		const std::string key2 = MakeShaderDdcKey(input2, ShaderTarget::D3D12);
		CHECK(key2 != key1);
		ShaderModuleCompile out2;
		CHECK(CompileOrLoadD3d12Shader(input2, out2, &cacheHit, error, options));
		CHECK(!cacheHit && g_CompileFnCalls.load() == 2);
		detail.clear();
		CHECK(SidecarHasDefault(out2.d3d12Reflection, "uExposure", 4.25f, detail));

		// Main file edit on disk recooks too; older keys stay cached and readable.
		std::string editedBody = kGfxBody;
		const std::string needle = "vec4(inPos, 1.0)";
		editedBody.replace(editedBody.find(needle), needle.size(), "vec4(inPos * 2.0, 1.0)");
		CHECK(WriteFileText(srcDir + "/TestLit.glsl", editedBody));
		ShaderCompileInput input3;
		CHECK(LoadGfxInput(srcDir, "Editable.glsl", input3));
		const std::string key3 = MakeShaderDdcKey(input3, ShaderTarget::D3D12);
		CHECK(key3 != key2 && key3 != key1);
		ShaderModuleCompile out3, oldAgain;
		CHECK(CompileOrLoadD3d12Shader(input3, out3, &cacheHit, error, options));
		CHECK(!cacheHit && g_CompileFnCalls.load() == 3);
		CHECK(CompileOrLoadD3d12Shader(input1, oldAgain, &cacheHit, error, options));
		CHECK(cacheHit && g_CompileFnCalls.load() == 3 && oldAgain.vertex.dxil == out1.vertex.dxil);

		// Packaged mode on a DXC-capable host build never invokes the compiler on a miss.
		D3d12ShaderCacheOptions packagedOptions = options;
		packagedOptions.packagedMode = 1;
		packagedOptions.ddcRoot = srcDir + "/empty-ddc";
		ShaderModuleCompile miss;
		const int invocationsBefore = g_ShaderCompilerInvocations;
		CHECK(!CompileOrLoadD3d12Shader(input3, miss, &cacheHit, error, packagedOptions));
		CHECK(!cacheHit && g_CompileFnCalls.load() == 3 && g_ShaderCompilerInvocations == invocationsBefore);
		CHECK(ExpectCookPackageHint(error, ".vert.dxil"));
		std::cout << "[expected-error] " << error << std::endl;

		// Offscreen optional in ArtifactExtensions, enforced when requested.
		DdcStore ddc(subDdc);
		CHECK(std::filesystem::remove(ddc.PathForKey(key3, ".vert.offscreen.dxil")));
		D3d12ShaderCacheOptions noOffOptions = options;
		noOffOptions.requireOffscreen = false;
		ShaderModuleCompile partial;
		CHECK(CompileOrLoadD3d12Shader(input3, partial, &cacheHit, error, noOffOptions));
		CHECK(cacheHit && partial.vertex.dxilOffscreen.empty() && g_CompileFnCalls.load() == 3);
		CHECK(CompileOrLoadD3d12Shader(input3, partial, &cacheHit, error, options));
		CHECK(!cacheHit && g_CompileFnCalls.load() == 4 && IsDxbc(partial.vertex.dxilOffscreen));
		return true;
	}

	void WritePakFile(const std::string &pakPath, const std::vector<ShaderArtifact> &artifacts,
		const std::vector<std::pair<size_t, std::string>> &omits, const DdcStore &ddc,
		const std::string &texRel)
	{
		auto writer = PakWriter::Create(pakPath);
		CHECK(writer != nullptr);
		std::vector<std::pair<std::string, std::string>> omitted;
		for (const auto &o : omits)
			omitted.emplace_back(artifacts[o.first].key, o.second);
		for (const auto &artifact : artifacts)
		{
			bool skip = false;
			for (const auto &om : omitted)
				if (om.first == artifact.key && om.second == artifact.extension)
					skip = true;
			if (!skip)
				CHECK(writer->AddEntry(ShaderArtifactPakKey(artifact, ddc), artifact.bytes, false));
		}
		if (!texRel.empty())
			CHECK(writer->AddEntry("DDC/" + texRel, TextureBytes(), false));
		std::string err;
		CHECK(writer->Finish(err));
	}

	bool BuildPakFixtures(const std::string &workDir, const std::string &srcDir, const std::string &pakDdcRoot)
	{
		CHECK(WriteFileText(srcDir + "/TestLitCommon.glsl", "uniform float uExposure = 1.5;\n"));
		CHECK(WriteFileText(srcDir + "/TestLit.glsl", kGfxBody));

		DdcStore ddc(pakDdcRoot);
		D3d12ShaderCacheOptions options;
		options.ddcRoot = pakDdcRoot;
		options.packagedMode = 0;

		ShaderCompileInput gfx, comp, uncooked;
		CHECK(LoadGfxInput(srcDir, "Resource/Shader/FixtureLit.glsl", gfx));
		gfx.sourcePath = "Resource/Shader/FixtureLit.glsl";
		comp = MakeCompInput("Resource/Shader/FixtureComp.glsl");
		uncooked = BuildShaderCompileInput("Resource/Shader/NotCooked.glsl",
			std::string("#version 430 core\n") + kGfxBody, { "NOT_COOKED=1" }, false, false);
		uncooked.emitD3d12 = true;
		uncooked.d3d12ShaderModel = 60;

		ShaderModuleCompile c1, c2;
		bool hit = false;
		std::string error;
		CHECK(CompileOrLoadD3d12Shader(gfx, c1, &hit, error, options) && !hit);
		CHECK(CompileOrLoadD3d12Shader(comp, c2, &hit, error, options) && !hit);

		const auto gfxArtifacts = MakeShaderArtifacts(gfx, c1, ShaderTarget::D3D12);
		const auto compArtifacts = MakeShaderArtifacts(comp, c2, ShaderTarget::D3D12);
		CHECK(gfxArtifacts.size() == 4 && compArtifacts.size() == 2);

		const std::string texKey = DdcStore::MakeKey("TEX_", kTextureSettings, HashUtil::Sha1Hex("texbytes"));
		const std::string texRel = texKey.substr(0, 2) + "/" + texKey.substr(2, 2) + "/" + texKey + ".ktx2";

		std::vector<ShaderArtifact> combined = gfxArtifacts;
		combined.insert(combined.end(), compArtifacts.begin(), compArtifacts.end());
		WritePakFile(workDir + "/complete.pak", combined, {}, ddc, texRel);
		// Index 2 is gfx .vert.offscreen.dxil; index 5 is comp .refl (after 4 gfx items).
		WritePakFile(workDir + "/incomplete.pak", combined, { { 2, ".vert.offscreen.dxil" }, { 5, ".refl" } }, ddc, "");

		CHECK(WriteManifest(workDir + "/manifest.bin", { { "gfx", gfx }, { "comp", comp }, { "uncooked", uncooked } }));
		return true;
	}

	int RunHost(const std::string &workDir, const std::string &runtimeExe)
	{
		const std::string srcDir = workDir + "/src";
		const std::string ddcRoot = workDir + "/ddc-host";
		std::error_code ec;
		std::filesystem::remove_all(workDir, ec);
		std::filesystem::create_directories(srcDir, ec);
		CHECK(WriteFileText(srcDir + "/TestLitCommon.glsl", "uniform float uExposure = 1.5;\n"));
		CHECK(WriteFileText(srcDir + "/TestLit.glsl", kGfxBody));

		TestDdcIdentityAndTextureIsolation(ddcRoot);
		TestColdWarmAndTargetedInvalidation(srcDir, ddcRoot);
		TestSourceEditRecook(srcDir, ddcRoot);
		// Restore fixture sources after source-edit test and build isolated paks.
		const std::string fixtureSrc = workDir + "/fixture-src";
		CHECK(WriteFileText(fixtureSrc + "/TestLitCommon.glsl", "uniform float uExposure = 1.5;\n"));
		CHECK(WriteFileText(fixtureSrc + "/TestLit.glsl", kGfxBody));
		BuildPakFixtures(workDir, fixtureSrc, workDir + "/ddc-pak");

		const std::vector<std::string> phases = { "pak-complete", "pak-incomplete", "pak-miss", "loose-ddc" };
		for (const auto &phase : phases)
		{
			std::string args = "\"" + runtimeExe + "\" --phase " + phase + " \"" + workDir + "\"";
			std::vector<char> cmdLine(args.begin(), args.end());
			cmdLine.push_back('\0');
			STARTUPINFOA si{};
			si.cb = sizeof(si);
			PROCESS_INFORMATION pi{};
			std::cout << "[host] launching runtime phase: " << phase << std::endl;
			const BOOL created = CreateProcessA(runtimeExe.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
				0, nullptr, nullptr, &si, &pi);
			CHECK(created != 0);
			if (!created)
			{
				std::cerr << "CreateProcessA failed: " << GetLastError() << std::endl;
				continue;
			}
			WaitForSingleObject(pi.hProcess, INFINITE);
			DWORD exitCode = 1;
			GetExitCodeProcess(pi.hProcess, &exitCode);
			CloseHandle(pi.hThread);
			CloseHandle(pi.hProcess);
			CHECK(exitCode == 0);
			if (exitCode != 0)
				std::cerr << "runtime phase " << phase << " exited rc=" << exitCode << std::endl;
		}
		return failures == 0 ? 0 : 1;
	}

#else // Packaged runtime half: FURY_WITH_DXC=0, no Slang/SPIRV-Cross/DXC libs.

	int RunRuntime(const std::string &phase, const std::string &workDir, const std::string &exeDir)
	{
		const std::string isolatedCwd = workDir + "/rt-cwd-" + phase;
		const std::string isolatedDdc = workDir + "/rt-ddc-" + phase;
		std::error_code ec;
		std::filesystem::create_directories(isolatedCwd, ec);
		std::filesystem::create_directories(isolatedDdc, ec);
		std::filesystem::current_path(isolatedCwd, ec);
		CHECK(!ec);
#ifdef _WIN32
		_putenv_s("FURY_DDC", isolatedDdc.c_str());
#endif

		CHECK(g_ShaderCompilerInvocations == 0);
		CHECK(g_CompileFnCalls.load() == 0);
#if PLATFORM_WINDOWS
		CHECK(NoCompilerModulesLoaded());
		CHECK(!std::filesystem::exists(exeDir + "/dxcompiler.dll"));
		CHECK(!std::filesystem::exists(exeDir + "/dxil.dll"));
		CHECK(!std::filesystem::exists(exeDir + "/slang.dll"));
		CHECK(!std::filesystem::exists(exeDir + "/slang-compiler.dll"));
#endif

		std::vector<ManifestEntry> entries;
		std::string texKey;
		std::vector<unsigned char> texBytes;
		CHECK(ReadManifest(workDir + "/manifest.bin", entries, texKey, texBytes));
		const ManifestEntry *gfx = FindEntry(entries, "gfx");
		const ManifestEntry *comp = FindEntry(entries, "comp");
		const ManifestEntry *uncooked = FindEntry(entries, "uncooked");
		CHECK(gfx && comp && uncooked);
		if (!gfx || !comp || !uncooked)
			return 1;

		// DXC revision/model/schema settings must produce the same keys in a
		// FURY_WITH_DXC=0 binary as in the DXC-enabled cook binary.
		CHECK(MakeShaderDdcKey(gfx->input, ShaderTarget::D3D12) == gfx->key);
		CHECK(MakeShaderDdcKey(comp->input, ShaderTarget::D3D12) == comp->key);

		DdcStore ddc(isolatedDdc);
		g_CompileFnCalls.store(0);
		std::string error;

		D3d12ShaderCacheOptions options;
		options.compileFn = &RejectingCompileFn;

		if (phase == "pak-complete")
		{
			CHECK(AssetBackend::MountPak(workDir + "/complete.pak", error));
			CHECK(AssetBackend::HasMountedPak());

			// Pak must carry cooked artifacts only: no GLSL sources.
			const auto allKeys = AssetBackend::ListPackedKeys("");
			CHECK(!allKeys.empty());
			for (const auto &key : allKeys)
				CHECK(key.size() < 5 || key.compare(key.size() - 5, 5, ".glsl") != 0);

			ShaderModuleCompile out;
			bool hit = false;
			CHECK(CompileOrLoadD3d12Shader(gfx->input, out, &hit, error, options));
			CHECK(hit && out.ok);
			std::vector<unsigned char> expected;
			CHECK(ArtifactPakBytes(ddc, gfx->key, ".vert.dxil", expected) && out.vertex.dxil == expected);
			CHECK(ArtifactPakBytes(ddc, gfx->key, ".frag.dxil", expected) && out.fragment.dxil == expected);
			CHECK(ArtifactPakBytes(ddc, gfx->key, ".vert.offscreen.dxil", expected) && out.vertex.dxilOffscreen == expected);
			CHECK(ArtifactPakBytes(ddc, gfx->key, ".refl", expected) && out.d3d12Reflection == expected);
			std::string detail;
			CHECK(SidecarHasDefault(out.d3d12Reflection, "uExposure", 1.5f, detail));

			ShaderModuleCompile compOut;
			CHECK(CompileOrLoadD3d12Shader(comp->input, compOut, &hit, error, options));
			CHECK(hit && IsDxbc(compOut.compute.dxil) && compOut.vertex.dxil.empty());
			CHECK(ArtifactPakBytes(ddc, comp->key, ".comp.dxil", expected) && compOut.compute.dxil == expected);
			D3D12ShaderSidecar compSidecar;
			CHECK(DeserializeD3D12Sidecar(compOut.d3d12Reflection, compSidecar, error));
			CHECK(compSidecar.stages.size() == 1 && compSidecar.stages[0].profile == "cs_6_0");

			// Unchanged texture key resolves from the pak too.
			const std::string recomputedTexKey = DdcStore::MakeKey("TEX_", kTextureSettings, HashUtil::Sha1Hex("texbytes"));
			CHECK(recomputedTexKey == texKey);
			CHECK(AssetBackend::ReadPackedBytes("DDC/" + texKey.substr(0, 2) + "/" + texKey.substr(2, 2) + "/" + texKey + ".ktx2", expected));
			CHECK(expected == texBytes);
		}
		else if (phase == "pak-incomplete")
		{
			CHECK(AssetBackend::MountPak(workDir + "/incomplete.pak", error));
			CHECK(AssetBackend::HasMountedPak());

			// Required offscreen missing: fail with hint, never compile.
			ShaderModuleCompile out;
			bool hit = true;
			CHECK(!CompileOrLoadD3d12Shader(gfx->input, out, &hit, error, options));
			CHECK(!hit);
			CHECK(ExpectCookPackageHint(error, ".vert.offscreen.dxil"));
			std::cout << "[expected-error] " << error << std::endl;

			// Optional offscreen: loads required runtime artifacts with empty dxilOffscreen.
			D3d12ShaderCacheOptions noOffOptions = options;
			noOffOptions.requireOffscreen = false;
			CHECK(CompileOrLoadD3d12Shader(gfx->input, out, &hit, error, noOffOptions));
			CHECK(hit && out.vertex.dxilOffscreen.empty() && IsDxbc(out.vertex.dxil) && IsDxbc(out.fragment.dxil));

			// Missing .refl fails with hint and zero compiler invocations.
			ShaderModuleCompile compOut;
			CHECK(!CompileOrLoadD3d12Shader(comp->input, compOut, &hit, error, options));
			CHECK(!hit && ExpectCookPackageHint(error, ".refl"));
			std::cout << "[expected-error] " << error << std::endl;
		}
		else if (phase == "pak-miss")
		{
			CHECK(AssetBackend::MountPak(workDir + "/complete.pak", error));
			// Auto packaged (mounted pak) and forced dev override on a compilerless binary.
			ShaderModuleCompile out;
			bool hit = true;
			CHECK(!CompileOrLoadD3d12Shader(uncooked->input, out, &hit, error, options));
			CHECK(!hit && ExpectCookPackageHint(error, ".vert.dxil"));
			std::cout << "[expected-error] " << error << std::endl;

			D3d12ShaderCacheOptions devOverride = options;
			devOverride.packagedMode = 0;
			CHECK(!CompileOrLoadD3d12Shader(uncooked->input, out, &hit, error, devOverride));
			CHECK(!hit && ExpectCookPackageHint(error, ".vert.dxil"));
		}
		else if (phase == "loose-ddc")
		{
			// Seed a loose warm DDC from pak bytes, unmount pak, and load with FURY_WITH_DXC=0.
			const std::string warmDdcRoot = workDir + "/warm-loose-ddc";
			std::filesystem::remove_all(warmDdcRoot, ec);
			DdcStore warmDdc(warmDdcRoot);
			CHECK(AssetBackend::MountPak(workDir + "/complete.pak", error));
			std::vector<ShaderArtifact> seed;
			for (const auto *entry : { gfx, comp })
			{
				const char *extsGfx[] = { ".vert.dxil", ".frag.dxil", ".vert.offscreen.dxil", ".refl" };
				const char *extsComp[] = { ".comp.dxil", ".refl" };
				const bool isComp = entry->id == "comp";
				const int n = isComp ? 2 : 4;
				for (int i = 0; i < n; ++i)
				{
					const char *ext = isComp ? extsComp[i] : extsGfx[i];
					ShaderArtifact artifact{ entry->key, ext, {} };
					CHECK(AssetBackend::ReadPackedBytes(PakKeyFor(warmDdc, entry->key, ext), artifact.bytes));
					seed.push_back(artifact);
				}
			}
			CHECK(StoreShaderArtifacts(warmDdc, seed, error));
			AssetBackend::UnmountAll();
			CHECK(!AssetBackend::HasMountedPak());
#ifdef _WIN32
			_putenv_s("FURY_DDC", warmDdcRoot.c_str());
#endif

			// Empty ddcRoot option exercises DdcStore::ResolveRoot via FURY_DDC env.
			D3d12ShaderCacheOptions envOptions = options;
			envOptions.packagedMode = -1;
			ShaderModuleCompile out, compOut;
			bool hit = false;
			CHECK(CompileOrLoadD3d12Shader(gfx->input, out, &hit, error, envOptions));
			CHECK(hit && out.ok && IsDxbc(out.vertex.dxil) && IsDxbc(out.vertex.dxilOffscreen));
			CHECK(CompileOrLoadD3d12Shader(comp->input, compOut, &hit, error, envOptions));
			CHECK(hit && IsDxbc(compOut.compute.dxil));

			// Cold loose DDC with FURY_WITH_DXC=0 fails cleanly with cook/package hint.
			D3d12ShaderCacheOptions coldOptions = options;
			coldOptions.ddcRoot = workDir + "/cold-empty-ddc";
			CHECK(!CompileOrLoadD3d12Shader(uncooked->input, out, &hit, error, coldOptions));
			CHECK(!hit && ExpectCookPackageHint(error, ".vert.dxil"));
			std::cout << "[expected-error] " << error << std::endl;
		}
		else
		{
			std::cerr << "unknown phase: " << phase << std::endl;
			return 1;
		}

		CHECK(g_ShaderCompilerInvocations == 0);
		CHECK(g_CompileFnCalls.load() == 0);
#if !FURY_SHADERCACHE_TEST_HOST
		CHECK(g_CompileGlslCalls.load() == 0);
#endif
#if PLATFORM_WINDOWS
		CHECK(NoCompilerModulesLoaded());
#endif
		AssetBackend::UnmountAll();
		if (failures == 0)
			std::cout << "runtime phase " << phase << " passed" << std::endl;
		return failures == 0 ? 0 : 1;
	}

#endif

}

int main(int argc, char **argv)
{
	Log<0>::Initialize(LogLevel::EROR, nullptr, false, LogFormatter{}, false);
	int rc = 1;
#if FURY_SHADERCACHE_TEST_HOST
	if (argc >= 4 && std::string(argv[1]) == "--host")
		rc = RunHost(argv[2], argv[3]);
	else
		std::cerr << "usage: --host <workDir> <runtimeExe>" << std::endl;
#else
	if (argc >= 4 && std::string(argv[1]) == "--phase")
	{
		char exePath[MAX_PATH] = { 0 };
		GetModuleFileNameA(nullptr, exePath, MAX_PATH);
		std::string exeDir = exePath;
		exeDir = exeDir.substr(0, exeDir.find_last_of("\\/"));
		rc = RunRuntime(argv[2], argv[3], exeDir);
	}
	else
		std::cerr << "usage: --phase <phase> <workDir>" << std::endl;
#endif
	Log<0>::Instance().reset();
	return rc;
}
