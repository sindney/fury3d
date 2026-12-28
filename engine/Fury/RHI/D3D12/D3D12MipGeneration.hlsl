// Signed DXIL in D3D12MipGenerationDxil.h is built from this file with pinned DXC (dxil.dll beside it):
//   dxc -T vs_6_0 -E VsFullscreen -Fo vs.dxil D3D12MipGeneration.hlsl
//   dxc -T ps_6_0 -E PsFilter -D SOURCE_2D|-D SOURCE_ARRAY|-D SOURCE_3D -Fo ps*.dxil D3D12MipGeneration.hlsl
cbuffer FilterParams : register(b0)
{
    float4 g_Params;
};

#if defined(SOURCE_ARRAY)
Texture2DArray g_Source : register(t0);
#elif defined(SOURCE_3D)
Texture3D g_Source : register(t0);
#else
Texture2D g_Source : register(t0);
#endif

SamplerState g_LinearSampler : register(s0);
SamplerState g_PointSampler : register(s1);

struct FullscreenOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

FullscreenOutput VsFullscreen(uint vertexId : SV_VertexID)
{
    float2 corners[3] = { float2(-1.0, 1.0), float2(3.0, 1.0), float2(-1.0, -3.0) };
    float2 corner = corners[vertexId];
    FullscreenOutput output;
    output.position = float4(corner, 0.0, 1.0);
    output.uv = float2(corner.x * 0.5 + 0.5, 0.5 - corner.y * 0.5);
    return output;
}

float4 PsFilter(FullscreenOutput input) : SV_Target0
{
#if defined(SOURCE_ARRAY)
    const float3 coord = float3(input.uv, 0.0);
#elif defined(SOURCE_3D)
    const float3 coord = float3(input.uv, g_Params.x);
#else
    const float2 coord = input.uv;
#endif
    if (g_Params.y > 0.5)
        return g_Source.SampleLevel(g_PointSampler, coord, 0);
    return g_Source.SampleLevel(g_LinearSampler, coord, 0);
}
