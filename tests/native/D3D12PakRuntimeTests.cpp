#include "Fury/AssetBackend.h"
#include "Fury/DdcStore.h"
#include "Fury/HashUtil.h"
#include "Fury/PakFile.h"
#include "Fury/ShaderCache.h"
#include "Fury/RHI/D3D12/D3D12IndirectConversion.h"
#include "Fury/RHI/D3D12/D3D12ShaderReflection.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#if PLATFORM_WINDOWS
#include <windows.h>
#endif

namespace fury
{
	std::atomic<int> g_CompileGlslCalls{ 0 };

	bool CompileGlslToMSL(const ShaderCompileInput &, ShaderModuleCompile &out)
	{
		++g_CompileGlslCalls;
		out.error = "packaged runtime invoked CompileGlslToMSL";
		return false;
	}

	extern int g_FileUtilLoadStringCalls;
}

namespace
{
	using namespace fury;

	struct Arguments
	{
		std::string phase;
		std::string pak;
		std::string envDdc;
		std::string bootKey;
		std::string bootSha1;
		std::string missingKey;
		std::string missingExt;
		std::string missingPakKey;
		int expectShaders = 0;
		int expectDxil = 0;
		int expectRefl = 0;
		int expectPackedDdc = 0;
	};

	int failures = 0;

	void Check(bool condition, const char *expression, int line)
	{
		if (condition) return;
		std::cerr << "FAILED (line " << line << "): " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression, __LINE__)

	bool ParseInt(const std::string &text, int &out)
	{
		char *end = nullptr;
		const long value = std::strtol(text.c_str(), &end, 10);
		if (end == text.c_str() || *end != '\0') return false;
		out = static_cast<int>(value);
		return true;
	}

	bool ParseArgs(int argc, char **argv, Arguments &args)
	{
		for (int i = 1; i + 1 < argc; i += 2)
		{
			const std::string key = argv[i];
			const std::string value = argv[i + 1];
			if (key == "--phase") args.phase = value;
			else if (key == "--pak") args.pak = value;
			else if (key == "--env-ddc") args.envDdc = value;
			else if (key == "--boot-key") args.bootKey = value;
			else if (key == "--boot-sha1") args.bootSha1 = value;
			else if (key == "--expect-shaders") { if (!ParseInt(value, args.expectShaders)) return false; }
			else if (key == "--expect-dxil") { if (!ParseInt(value, args.expectDxil)) return false; }
			else if (key == "--expect-refl") { if (!ParseInt(value, args.expectRefl)) return false; }
			else if (key == "--expect-packed-ddc") { if (!ParseInt(value, args.expectPackedDdc)) return false; }
			else if (key == "--missing-key") args.missingKey = value;
			else if (key == "--missing-ext") args.missingExt = value;
			else if (key == "--missing-pak-key") args.missingPakKey = value;
			else return false;
		}
		return (args.phase == "complete" || args.phase == "complete-nosrc"
			|| args.phase == "negative" || args.phase == "negative-indirect")
			&& !args.pak.empty() && !args.envDdc.empty() && args.expectShaders > 0
			&& args.expectDxil > 0 && args.expectRefl > 0;
	}

	bool EndsWith(const std::string &text, const std::string &suffix)
	{
		return text.size() >= suffix.size()
			&& text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
	}

	std::string RelativeDdcPath(const DdcStore &ddc, const std::string &key, const std::string &extension)
	{
		const auto path = std::filesystem::path(ddc.PathForKey(key, extension));
		const auto relative = path.lexically_relative(std::filesystem::path(ddc.Root()));
		if (!relative.empty() && *relative.begin() != "..") return relative.generic_string();
		return path.generic_string();
	}

	bool ValidateDxbc(const std::vector<unsigned char> &bytes)
	{
		if (bytes.size() < 32 || std::memcmp(bytes.data(), "DXBC", 4) != 0) return false;
		uint32_t containerSize = 0, partCount = 0;
		std::memcpy(&containerSize, bytes.data() + 24, 4);
		std::memcpy(&partCount, bytes.data() + 28, 4);
		if (containerSize != bytes.size() || partCount == 0 || partCount > 64
			|| 32ull + static_cast<uint64_t>(partCount) * 4ull > bytes.size()) return false;
		for (uint32_t i = 0; i < partCount; ++i)
		{
			uint32_t offset = 0;
			std::memcpy(&offset, bytes.data() + 32 + i * 4, 4);
			if (offset >= bytes.size()) return false;
		}
		return true;
	}

	size_t CountFilesUnder(const std::string &root)
	{
		size_t count = 0;
		std::error_code ec;
		if (!std::filesystem::exists(root, ec)) return 0;
		for (const auto &entry : std::filesystem::recursive_directory_iterator(root, ec))
			if (entry.is_regular_file(ec)) ++count;
		return count;
	}

	size_t CountSourceFilesUnder(const std::string &root)
	{
		size_t count = 0;
		std::error_code ec;
		if (!std::filesystem::exists(root, ec)) return 0;
		for (const auto &entry : std::filesystem::recursive_directory_iterator(root, ec))
		{
			if (!entry.is_regular_file(ec)) continue;
			const std::string ext = entry.path().extension().string();
			if (ext == ".glsl" || ext == ".hlsl" || ext == ".h" || ext == ".hpp"
				|| ext == ".c" || ext == ".cc" || ext == ".cpp" || ext == ".cxx"
				|| ext == ".json" || ext == ".cmake" || ext == ".txt") ++count;
		}
		return count;
	}

	int CompilerModulesLoaded()
	{
		int count = 0;
#if PLATFORM_WINDOWS
		for (const char *name : { "dxcompiler.dll", "dxil.dll", "slang.dll", "slang-compiler.dll",
			"slang-glslang.dll", "slang-llvm.dll", "slang-glsl-module.dll" })
			if (GetModuleHandleA(name) != nullptr) ++count;
#endif
		return count;
	}

	std::string JsonString(const std::string &value)
	{
		std::string out = "\"";
		for (char c : value)
		{
			if (c == '\\' || c == '"') out += '\\';
			if (c == '\n') out += "\\n";
			else if (c == '\r') out += "\\r";
			else if (c == '\t') out += "\\t";
			else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
			else out += c;
		}
		out += '"';
		return out;
	}

	void EmitSummary(const Arguments &args, int shaders, int dxil, int refl, int reflOk,
		int nativeCount, uint32_t maxRootDwords, const std::string &expectedError)
	{
		const size_t cwdSourceFiles = CountSourceFilesUnder(".");
		const size_t cwdFiles = CountFilesUnder(".");
		std::cout << "CONSUMER_SUMMARY {"
			<< "\"phase\":" << JsonString(args.phase)
			<< ",\"compiler_modules_loaded\":" << CompilerModulesLoaded()
			<< ",\"compile_glsl_to_msl_calls\":" << g_CompileGlslCalls.load()
			<< ",\"fileutil_loadstring_calls\":" << g_FileUtilLoadStringCalls
			<< ",\"shader_compiler_invocations\":" << g_ShaderCompilerInvocations
			<< ",\"env_ddc_files_after\":" << CountFilesUnder(args.envDdc)
			<< ",\"cwd_source_files\":" << cwdSourceFiles
			<< ",\"cwd_regular_files\":" << cwdFiles
			<< ",\"shaders_resolved\":" << shaders
			<< ",\"dxil_signed_ok\":" << dxil
			<< ",\"refl_entries\":" << refl
			<< ",\"refl_deserialized_ok\":" << reflOk
			<< ",\"native_conversion_entries\":" << nativeCount
			<< ",\"max_root_dwords\":" << maxRootDwords
			<< ",\"expected_error\":" << JsonString(expectedError)
			<< ",\"expected_packed_ddc\":" << args.expectPackedDdc
			<< ",\"boot_key\":" << JsonString(args.bootKey)
			<< ",\"boot_sha1\":" << JsonString(args.bootSha1)
			<< ",\"failures\":" << failures << "}\n";
	}

	std::shared_ptr<PakFile> MountPak(const Arguments &args)
	{
		std::string error;
		const bool mounted = AssetBackend::MountPak(args.pak, error);
		CHECK(mounted);
		if (!mounted)
		{
			std::cerr << "pak mount failed: " << error << std::endl;
			return nullptr;
		}
		auto mounts = AssetBackend::MountedPaks();
		CHECK(mounts.size() == 1);
		if (mounts.empty()) return nullptr;
		auto pak = mounts.front();
		CHECK(pak->BootEntry() == args.bootKey);
		std::vector<unsigned char> boot;
		std::string bootError;
		CHECK(pak->ReadEntry(args.bootKey, boot, bootError));
		if (!boot.empty()) CHECK(HashUtil::Sha1Hex(boot.data(), boot.size()) == args.bootSha1);
		return pak;
	}

	void RunComplete(const Arguments &args)
	{
		auto pak = MountPak(args);
		if (!pak) return;
		const std::string conversionKey = D3D12IndirectConversionCacheKey();
		int shaders = 0, dxil = 0, refl = 0, reflOk = 0, nativeCount = 0;
		uint32_t maxRootDwords = 0;
		for (const auto &key : pak->ListKeys())
		{
			if (key.compare(0, 4, "DDC/") != 0) continue;
			++shaders;
			std::vector<unsigned char> bytes;
			std::string error;
			CHECK(pak->ReadEntry(key, bytes, error));
			if (EndsWith(key, ".refl"))
			{
				++refl;
				D3D12ShaderSidecar sidecar;
				if (DeserializeD3D12Sidecar(bytes, sidecar, error))
				{
					++reflOk;
					maxRootDwords = std::max(maxRootDwords, sidecar.rootLayout.rootDwords);
				}
				else
					std::cerr << "sidecar rejected: " << key << ": " << error << std::endl;
				continue;
			}
			if (!EndsWith(key, ".dxil")) continue;
			CHECK(ValidateDxbc(bytes));
			++dxil;
			const std::string filename = std::filesystem::path(key).filename().string();
			if (filename == conversionKey + ".comp.dxil")
			{
				++nativeCount;
				CHECK(key == "DDC/" + RelativeDdcPath(DdcStore(args.envDdc), conversionKey, ".comp.dxil"));
			}
		}
		CHECK(shaders == args.expectShaders);
		CHECK(dxil == args.expectDxil);
		CHECK(refl == args.expectRefl && reflOk == args.expectRefl);
		CHECK(nativeCount == 1);
		EmitSummary(args, shaders, dxil, refl, reflOk, nativeCount, maxRootDwords, "");
	}

	void RunNegative(const Arguments &args)
	{
		auto pak = MountPak(args);
		if (!pak) return;
		int packedDdc = 0;
		for (const auto &key : pak->ListKeys())
			if (key.compare(0, 4, "DDC/") == 0) ++packedDdc;
		CHECK(packedDdc == args.expectPackedDdc);

		std::string expectedError;
		if (args.phase == "negative-indirect")
		{
			std::vector<unsigned char> bytes;
			bool cacheHit = true;
			const bool ok = LoadD3d12IndirectConversion(bytes, args.envDdc, &cacheHit, expectedError);
			CHECK(!ok && !cacheHit && bytes.empty());
			CHECK(expectedError.find(args.missingKey) != std::string::npos);
			CHECK(expectedError.find("cook") != std::string::npos
				&& expectedError.find("package") != std::string::npos
				&& expectedError.find("--rhi=d3d12") != std::string::npos);
		}
		else
		{
			const std::string rel = RelativeDdcPath(DdcStore(args.envDdc), args.missingKey, args.missingExt);
			std::vector<unsigned char> bytes;
			CHECK(!AssetBackend::ReadPackedBytes("DDC/" + rel, bytes));
			expectedError = "D3D12 shader artifact missing: " + rel;
		}
		std::cout << args.missingPakKey << "\n" << args.missingKey << "\n";
		EmitSummary(args, 0, 0, 0, 0, 0, 0, expectedError);
	}
}

int main(int argc, char **argv)
{
	Arguments args;
	if (!ParseArgs(argc, argv, args))
	{
		std::cerr << "usage: d3d12_pak_runtime_tests --phase <phase> --pak <pak> --env-ddc <dir> ..." << std::endl;
		return 2;
	}
	if (args.phase == "negative" || args.phase == "negative-indirect") RunNegative(args);
	else RunComplete(args);
	AssetBackend::UnmountAll();
	return failures == 0 ? 0 : 1;
}
