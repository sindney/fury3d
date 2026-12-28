#ifndef _FURY_D3D12_ENUM_MAP_H_
#define _FURY_D3D12_ENUM_MAP_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <dxgiformat.h>

#include "Fury/EnumUtil.h"
#include "Fury/RHI/RHITypes.h"

namespace fury
{
	namespace D3D12EnumMap
	{
		FURY_API D3D12_BLEND BlendModeSrc(BlendMode mode);
		FURY_API D3D12_BLEND BlendModeDest(BlendMode mode);
		FURY_API D3D12_BLEND_OP BlendModeOp(BlendMode mode);
		FURY_API bool BlendEnabled(BlendMode mode);
		FURY_API D3D12_COMPARISON_FUNC Compare(CompareMode mode);
		FURY_API D3D12_CULL_MODE Cull(CullMode mode);
		FURY_API D3D12_PRIMITIVE_TOPOLOGY Primitive(RHIPrimitiveMode mode);
		FURY_API D3D12_PRIMITIVE_TOPOLOGY_TYPE PrimitiveType(RHIPrimitiveMode mode);
		FURY_API D3D12_FILL_MODE Fill(RHIFillMode mode);
		FURY_API DXGI_FORMAT VertexFormat(RHIVertexFormat format);
		FURY_API DXGI_FORMAT IndexFormat(bool index32);
		FURY_API D3D12_RESOURCE_DIMENSION TextureDimension(TextureType type);
		FURY_API D3D12_SRV_DIMENSION TextureViewDimension(TextureType type);
		FURY_API DXGI_FORMAT PixelFormat(TextureFormat format);
		FURY_API DXGI_FORMAT ResourceFormat(TextureFormat format);
		FURY_API DXGI_FORMAT ShaderResourceFormat(TextureFormat format);
		FURY_API TextureFormat ExpandTo4Channels(TextureFormat format);
		FURY_API bool IsDepthFormat(TextureFormat format);
		FURY_API bool IsStencilFormat(TextureFormat format);
		FURY_API unsigned int BytesPerBlock(TextureFormat format);
		FURY_API unsigned int BlockEdge(TextureFormat format);
		FURY_API D3D12_FILTER SamplerFilter(FilterMode mode, bool comparison = false);
		FURY_API D3D12_TEXTURE_ADDRESS_MODE SamplerWrap(WrapMode mode);
		FURY_API D3D12_RESOURCE_FLAGS BufferResourceFlags(const RHIBufferDesc &desc);
		FURY_API D3D12_RESOURCE_STATES BufferState(const RHIBufferDesc &desc);
	}
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_ENUM_MAP_H_
