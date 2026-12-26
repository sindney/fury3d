#include "Fury/RHI/D3D12/D3D12Dxc.h"

#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
	using Microsoft::WRL::ComPtr;

	uint32_t ReadLe32(const uint8_t *p)
	{
		return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
	}

	bool Compile(const std::string &stage, const std::string &entry, const std::string &profile,
		const std::string &hlsl, std::vector<unsigned char> &dxil, std::string &error)
	{
		fury::D3D12DxcRequest request;
		request.shader = "native-pso";
		request.stage = stage;
		request.permutation = "production-test";
		request.entryPoint = entry;
		request.profile = profile;
		request.hlsl = hlsl;
		fury::D3D12DxcOutput output;
		if (!fury::CompileD3d12Hlsl(request, output, error)) return false;
		dxil = std::move(output.dxil);
		return fury::ValidateD3d12Dxil(dxil, request.shader, request.stage,
			request.permutation, request.profile, error);
	}
}

int main()
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	std::string error;
	const std::string vsSource =
		"float4 vs_main(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 1.0 : -1.0, id == 2 ? 1.0 : -1.0, 0.0, 1.0); }\n";
	const std::string psSource = "float4 ps_main() : SV_Target0 { return float4(1.0, 0.0, 0.0, 1.0); }\n";
	std::vector<unsigned char> vs;
	std::vector<unsigned char> ps;
	if (!Compile("vertex", "vs_main", "vs_6_0", vsSource, vs, error) ||
		!Compile("fragment", "ps_main", "ps_6_0", psSource, ps, error))
	{
		printf("error=%s\nresult=FAIL\n", error.c_str());
		return 1;
	}
	printf("vs_signed_size=%llu\n", static_cast<unsigned long long>(vs.size()));
	printf("ps_signed_size=%llu\n", static_cast<unsigned long long>(ps.size()));

	ComPtr<ID3D12Debug> debug;
	if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))) && debug) debug->EnableDebugLayer();
	ComPtr<IDXGIFactory6> factory;
	HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
	if (FAILED(hr))
	{
		printf("error=CreateDXGIFactory2\nresult=FAIL\n");
		return 1;
	}
	ComPtr<IDXGIAdapter1> adapter;
	ComPtr<IDXGIAdapter1> candidate;
	uint32_t index = 0;
	while (factory->EnumAdapterByGpuPreference(index++, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
		IID_PPV_ARGS(&candidate)) != DXGI_ERROR_NOT_FOUND)
	{
		DXGI_ADAPTER_DESC1 desc = {};
		candidate->GetDesc1(&desc);
		if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0)
		{
			adapter = candidate;
			break;
		}
		candidate.Reset();
	}
	if (!adapter)
	{
		printf("error=no hardware adapter\nresult=FAIL\n");
		return 1;
	}
	ComPtr<ID3D12Device> device;
	hr = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
	if (FAILED(hr))
	{
		printf("error=D3D12CreateDevice 0x%08X\nresult=FAIL\n", static_cast<unsigned int>(hr));
		return 1;
	}
	D3D12_ROOT_SIGNATURE_DESC rootDesc = {};
	ComPtr<ID3DBlob> rootBlob;
	ComPtr<ID3DBlob> rootError;
	hr = D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &rootBlob, &rootError);
	ComPtr<ID3D12RootSignature> root;
	if (SUCCEEDED(hr)) hr = device->CreateRootSignature(0, rootBlob->GetBufferPointer(), rootBlob->GetBufferSize(),
		IID_PPV_ARGS(&root));
	if (FAILED(hr))
	{
		printf("error=CreateRootSignature 0x%08X\nresult=FAIL\n", static_cast<unsigned int>(hr));
		return 1;
	}
	D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
	psoDesc.pRootSignature = root.Get();
	psoDesc.VS.pShaderBytecode = vs.data();
	psoDesc.VS.BytecodeLength = vs.size();
	psoDesc.PS.pShaderBytecode = ps.data();
	psoDesc.PS.BytecodeLength = ps.size();
	psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
	psoDesc.SampleMask = UINT_MAX;
	psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
	psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
	psoDesc.RasterizerState.DepthClipEnable = TRUE;
	psoDesc.DepthStencilState.DepthEnable = FALSE;
	psoDesc.DepthStencilState.StencilEnable = FALSE;
	psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	psoDesc.NumRenderTargets = 1;
	psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
	psoDesc.DSVFormat = DXGI_FORMAT_UNKNOWN;
	psoDesc.SampleDesc.Count = 1;
	ComPtr<ID3D12PipelineState> pso;
	hr = device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pso));
	printf("native_pso_create_hr=0x%08X\n", static_cast<unsigned int>(hr));
	if (FAILED(hr) || !pso)
	{
		printf("result=FAIL\n");
		return 1;
	}

	const std::string cs66Source =
		"RWByteAddressBuffer gAtomic : register(u0, space0);\n"
		"[numthreads(1, 1, 1)] void cs_main() { gAtomic.InterlockedMin64(0, 1); }\n";
	std::vector<unsigned char> cs66;
	if (!Compile("compute", "cs_main", "cs_6_6", cs66Source, cs66, error))
	{
		printf("error=%s\nresult=FAIL\n", error.c_str());
		return 1;
	}
	printf("cs66_signed_size=%llu\n", static_cast<unsigned long long>(cs66.size()));

	fury::D3D12DxcRequest bad;
	bad.shader = "native-negative";
	bad.stage = "fragment";
	bad.permutation = "invalid-hlsl";
	bad.entryPoint = "ps_main";
	bad.profile = "ps_6_0";
	bad.hlsl = "float4 ps_main() : SV_Target0 { return undeclared_negative_symbol; }\n";
	fury::D3D12DxcOutput badOutput;
	const bool badRejected = !fury::CompileD3d12Hlsl(bad, badOutput, error) &&
		error.find("shader=native-negative stage=fragment permutation=invalid-hlsl profile=ps_6_0") != std::string::npos;
	printf("invalid_hlsl_rejected=%s\n", badRejected ? "true" : "false");
	printf("invalid_hlsl_error=%s\n", error.c_str());

	std::vector<unsigned char> corrupted = ps;
	bool flipped = false;
	if (corrupted.size() > 64)
	{
		const uint32_t parts = ReadLe32(corrupted.data() + 28);
		for (uint32_t i = 0; i < parts && 32ull + parts * 4ull <= corrupted.size(); ++i)
		{
			const uint32_t offset = ReadLe32(corrupted.data() + 32 + i * 4);
			if (static_cast<uint64_t>(offset) + 16 <= corrupted.size() &&
				std::memcmp(corrupted.data() + offset, "DXIL", 4) == 0)
			{
				corrupted[offset + 16] ^= 0xFF;
				flipped = true;
				break;
			}
		}
	}
	error.clear();
	const bool dxilRejected = flipped && !fury::ValidateD3d12Dxil(corrupted,
		"native-negative", "fragment", "invalid-dxil", "ps_6_0", error) &&
		error.find("shader=native-negative stage=fragment permutation=invalid-dxil profile=ps_6_0") != std::string::npos;
	printf("invalid_dxil_rejected=%s\n", dxilRejected ? "true" : "false");
	printf("invalid_dxil_error=%s\n", error.c_str());
	const bool pass = badRejected && dxilRejected;
	printf("result=%s\n", pass ? "PASS" : "FAIL");
	return pass ? 0 : 1;
}
