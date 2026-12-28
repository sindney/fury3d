#include "Fury/AssetBackend.h"
#include "Fury/ConfigLayers.h"
#include "Fury/ConsoleManager.h"
#include "Fury/RHI/RHIBackend.h"
#include "Fury/RHI/RHITypes.h"
#include "Fury/ShaderCache.h"

#if FURY_RHI_WEBGPU
#include "Fury/RHI/WebGPU/RHIWebGPUDevice.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace fury
{
	extern RHIDevice *GRHIDevice;

	RHIDevice *CreateOpenGLDevice(const RHIWindowInfo &window)
	{
		(void)window;
		return nullptr;
	}

#if FURY_RHI_VULKAN
	RHIDevice *CreateVulkanDevice(const RHIWindowInfo &window)
	{
		(void)window;
		return nullptr;
	}
#endif

#if FURY_RHI_WEBGPU
	RHIDevice *CreateWebGPUDevice(const RHIWindowInfo &window)
	{
		(void)window;
		return nullptr;
	}
#endif

	bool LoadShaderSource(const std::string &path, std::string &source, std::string &error)
	{
		(void)path; (void)source; (void)error;
		return false;
	}

	ShaderCompileInput BuildShaderCompileInput(const std::string &name, const std::string &source,
		const std::vector<std::string> &defines, bool withEditor, bool withDebugOverlay)
	{
		(void)name; (void)source; (void)defines; (void)withEditor; (void)withDebugOverlay;
		return ShaderCompileInput{};
	}

	ShaderCompileInput BuildComputeShaderCompileInput(const std::string &name, const std::string &source,
		const std::vector<std::string> &defines, bool withEditor, bool withDebugOverlay)
	{
		(void)name; (void)source; (void)defines; (void)withEditor; (void)withDebugOverlay;
		return ShaderCompileInput{};
	}

	bool AssetBackend::ReadAssetBytes(const std::string &resolvedPath, std::vector<unsigned char> &out)
	{
		(void)resolvedPath; (void)out;
		return false;
	}
}

#if FURY_RHI_WEBGPU
namespace fury
{
	bool RHIWebGPUDevice::ProbeActiveDevice(int width, int height)
	{
		(void)width; (void)height;
		return false;
	}
}
#endif

namespace
{
	int failures = 0;

	void Check(bool condition, const std::string &label)
	{
		if (condition) return;
		std::cerr << "FAILED: " << label << "\n";
		++failures;
	}

	std::string Join(const std::vector<std::string> &items)
	{
		std::string out;
		for (size_t i = 0; i < items.size(); ++i)
		{
			if (i != 0) out += ",";
			out += items[i];
		}
		return out;
	}

	void CheckBackendFromString(const std::string &name, bool expected_ok, fury::RHIBackend expected)
	{
		fury::RHIBackend backend = fury::RHIBackend::VULKAN;
		const bool ok = fury::RHI::BackendFromString(name, backend);
		Check(ok == expected_ok, "BackendFromString('" + name + "') ok=" + std::to_string(ok));
		if (expected_ok && ok)
			Check(backend == expected, "BackendFromString('" + name + "') value=" + fury::RHI::BackendToString(backend));
	}
}

int main(int argc, char **argv)
{
	using namespace fury;

	if (argc < 2)
	{
		std::cerr << "usage: probe facts|create_null|resolve ...\n";
		return 2;
	}
	const std::string mode = argv[1];

	if (mode == "facts" && argc == 5)
	{
		const std::string expected_csv = argv[2];
		const bool expect_compiled = std::string(argv[3]) == "1";
		const bool expect_supported = std::string(argv[4]) == "1";

		Check(static_cast<unsigned int>(RHIBackend::D3D12) == static_cast<unsigned int>(RHIBackend::WEBGPU) + 1,
			"D3D12 enum appended after WEBGPU");
		Check(RHI::BackendToString(RHIBackend::D3D12) == "d3d12", "BackendToString(D3D12)");

		CheckBackendFromString("d3d12", true, RHIBackend::D3D12);
		CheckBackendFromString("D3D12", true, RHIBackend::D3D12);
		CheckBackendFromString("D3d12", true, RHIBackend::D3D12);
		CheckBackendFromString("d3D12", true, RHIBackend::D3D12);
		CheckBackendFromString("dx12", false, RHIBackend::OPENGL);
		CheckBackendFromString("DX12", false, RHIBackend::OPENGL);
		CheckBackendFromString("d3d", false, RHIBackend::OPENGL);
		CheckBackendFromString("d3d123", false, RHIBackend::OPENGL);
		CheckBackendFromString("xd3d12", false, RHIBackend::OPENGL);
		CheckBackendFromString("d3d12 ", false, RHIBackend::OPENGL);
		CheckBackendFromString(" d3d12", false, RHIBackend::OPENGL);
		CheckBackendFromString("d3d12\t", false, RHIBackend::OPENGL);
		CheckBackendFromString("", false, RHIBackend::OPENGL);
		CheckBackendFromString("opengl", true, RHIBackend::OPENGL);
		CheckBackendFromString("vulkan", true, RHIBackend::VULKAN);

		const bool compiled = RHI::IsBackendCompiled(RHIBackend::D3D12);
		const bool supported = RHI::IsBackendSupported(RHIBackend::D3D12);
		Check(compiled == expect_compiled, "IsBackendCompiled(D3D12)");
		Check(supported == expect_supported, "IsBackendSupported(D3D12)");
		Check(!supported || compiled, "supported implies compiled");

		const auto names = RHI::GetSupportedBackendNames();
		const std::string csv = Join(names);
		std::cout << "FACTS_SUPPORTED=" << csv << "\n";
		Check(csv == expected_csv, "GetSupportedBackendNames expected '" + expected_csv + "' got '" + csv + "'");

		const auto backends = RHI::GetSupportedBackends();
		Check(backends.size() == names.size(), "GetSupportedBackends size matches names");
		for (size_t i = 0; i < backends.size(); ++i)
		{
			Check(RHI::IsBackendSupported(backends[i]), "GetSupportedBackends entry is supported");
			if (i < names.size())
				Check(RHI::BackendToString(backends[i]) == names[i], "BackendToString matches names at " + std::to_string(i));
		}

		// Canonical relative order must be GL, Vulkan, Metal, D3D12, WebGPU.
		const std::vector<std::string> canonical = { "opengl", "vulkan", "metal", "d3d12", "webgpu" };
		int last_pos = -1;
		for (const std::string &entry : names)
		{
			auto it = std::find(canonical.begin(), canonical.end(), entry);
			Check(it != canonical.end(), "known canonical backend name " + entry);
			if (it != canonical.end())
			{
				const size_t pos = static_cast<size_t>(it - canonical.begin());
				Check(static_cast<int>(pos) > last_pos, "canonical order for " + entry);
				last_pos = static_cast<int>(pos);
			}
		}
	}
	else if (mode == "create_null")
	{
		Check(GRHIDevice == nullptr, "GRHIDevice starts null");
		RHIWindowInfo window{};
		RHIDevice *created = RHI::CreateDevice(RHIBackend::D3D12, window);
		const bool expectDevice = FURY_RHI_D3D12 && PLATFORM_WINDOWS;
		Check((created != nullptr) == expectDevice,
			expectDevice ? "CreateDevice(D3D12) creates an offscreen device"
				: "CreateDevice(D3D12) is unavailable on this platform/build");
		Check(GRHIDevice == created, "CreateDevice(D3D12) leaves the expected device installed");
		if (created != nullptr)
		{
			delete created;
			GRHIDevice = nullptr;
		}
		Check(RHI::CreateDevice(RHIBackend::METAL, window) == nullptr || PLATFORM_MACOS != 0,
			"CreateDevice(METAL) unsupported off macOS");
	}
	else if (mode == "resolve" && argc == 5)
	{
		const std::string expected = argv[2];
		const std::string cli = argv[3];
		const std::string lua = argv[4];

		ConsoleStartupReadOnlyVariable<std::string> rhi_var("r.rhi", "opengl",
			"RHI backend for startup; restart required", "render", &ConsoleManager::Instance(),
			[](const std::string &value, std::string &error) {
				RHIBackend backend;
				if (RHI::BackendFromString(value, backend) && RHI::IsBackendSupported(backend) &&
					RHI::BackendToString(backend) == ConsoleManager::CanonicalName(value)) return true;
				error = "r.rhi must name a supported backend";
				return false;
			});
		Check(rhi_var.IsRegistered(), "r.rhi CVar registered");

		if (cli != "-")
			RHI::SetCommandLineBackend(cli);
		const RHIBackend resolved = RHI::ResolveBackend(lua == "-" ? std::string() : lua);
		const std::string name = RHI::BackendToString(resolved);
		std::cout << "RESOLVED=" << name << "\n";
		Check(name == expected, "ResolveBackend expected '" + expected + "' got '" + name + "'");
	}
	else
	{
		std::cerr << "bad probe arguments\n";
		return 2;
	}

	if (failures != 0)
	{
		std::cout.flush();
		std::cerr.flush();
		return 1;
	}
	std::cout << "PROBE_OK" << std::endl;
	return 0;
}
