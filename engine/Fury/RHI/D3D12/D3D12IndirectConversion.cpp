#include "Fury/RHI/D3D12/D3D12IndirectConversion.h"

#include "Fury/DdcStore.h"
#include "Fury/HashUtil.h"
#include "Fury/ShaderCache.h"

#if defined(FURY_WITH_DXC) && FURY_WITH_DXC && defined(PLATFORM_WINDOWS) && PLATFORM_WINDOWS
#include "Fury/RHI/D3D12/D3D12Dxc.h"
#endif

namespace fury
{
	const char *const D3D12IndirectConversionSource = R"HLSL(
struct CanonicalRecord
{
	uint indexCount;
	uint instanceCount;
	uint firstIndex;
	int vertexOffset;
	uint firstInstance;
};

struct NativeRecord
{
	uint visibleRecordId;
	uint indexCount;
	uint instanceCount;
	uint firstIndex;
	int vertexOffset;
	uint startInstanceLocation;
};

cbuffer ConvertConstants : register(b0, space0)
{
	uint canonicalCount;
	uint visibleCount;
};

StructuredBuffer<CanonicalRecord> Canonical : register(t0, space0);
RWStructuredBuffer<NativeRecord> NativeRecords : register(u0, space0);
RWBuffer<uint> NativeCount : register(u1, space0);

[numthreads(1, 1, 1)]
void cs_main(uint3 dispatchId : SV_DispatchThreadID)
{
	for (uint i = 0; i < canonicalCount; ++i)
	{
		CanonicalRecord c = Canonical[i];
		NativeRecord n;
		n.visibleRecordId = c.firstInstance;
		n.indexCount = c.indexCount;
		n.instanceCount = c.instanceCount;
		n.firstIndex = c.firstIndex;
		n.vertexOffset = int(c.vertexOffset);
		n.startInstanceLocation = 0;
		NativeRecords[i] = n;
	}
	NativeCount[0] = visibleCount;
}
)HLSL";

	std::string D3D12IndirectConversionCacheKey()
	{
#if defined(FURY_DXC_VERSION)
		const std::string dxcRevision = FURY_DXC_VERSION;
#else
		const std::string dxcRevision = "v1.10.2611";
#endif
		const std::string settings = "version=" + std::to_string(D3D12IndirectConversionVersion)
			+ "|dxc=" + dxcRevision + "|profile=cs_6_0|layout=canonical20-native24-root32";
		return DdcStore::MakeKey("D3DIC_", settings, HashUtil::Sha1Hex(D3D12IndirectConversionSource));
	}

	bool LoadD3d12IndirectConversion(std::vector<unsigned char> &dxil, const std::string &ddcRoot,
		bool *cacheHit, std::string &error)
	{
		dxil.clear();
		error.clear();
		if (cacheHit) *cacheHit = false;
		DdcStore ddc(DdcStore::ResolveRoot(ddcRoot));
		const std::string key = D3D12IndirectConversionCacheKey();
		if (LoadShaderArtifact(ddc, key, ".comp.dxil", dxil) && !dxil.empty())
		{
			if (cacheHit) *cacheHit = true;
			return true;
		}

#if defined(FURY_WITH_DXC) && FURY_WITH_DXC && defined(PLATFORM_WINDOWS) && PLATFORM_WINDOWS
		D3D12DxcRequest request;
		request.shader = "D3D12IndirectConversion";
		request.stage = "compute";
		request.permutation = "version=" + std::to_string(D3D12IndirectConversionVersion);
		request.entryPoint = "cs_main";
		request.profile = "cs_6_0";
		request.hlsl = D3D12IndirectConversionSource;
		D3D12DxcOutput compiled;
		if (!CompileD3d12Hlsl(request, compiled, error))
			return false;
		if (!ValidateD3d12Dxil(compiled.dxil, request.shader, request.stage,
			request.permutation, request.profile, error))
			return false;
		if (!StoreShaderArtifacts(ddc, { { key, ".comp.dxil", compiled.dxil } }, error))
			return false;
		dxil = std::move(compiled.dxil);
		return true;
#else
		error = "D3D12 indirect conversion DXIL missing: " + ddc.PathForKey(key, ".comp.dxil")
			+ "; run furye-cli cook/package with --rhi=d3d12 before running without DXC";
		return false;
#endif
	}
}
