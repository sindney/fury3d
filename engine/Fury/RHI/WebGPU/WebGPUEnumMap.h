#ifndef _FURY_RHI_WEBGPU_ENUM_MAP_H_
#define _FURY_RHI_WEBGPU_ENUM_MAP_H_

#include <webgpu/webgpu.h>

#include "Fury/RHI/RHITypes.h"

namespace fury::WebGPUEnumMap
{
	WGPUTextureFormat TextureFormat(fury::TextureFormat format);
	WGPUTextureDimension TextureDimension(TextureType type);
	WGPUTextureViewDimension TextureViewDimension(TextureType type);
	WGPUBufferUsage BufferUsage(const RHIBufferDesc& desc);
	WGPUAddressMode AddressMode(WrapMode mode);
	void SamplerFilters(FilterMode mode, WGPUFilterMode& mag, WGPUFilterMode& min, WGPUMipmapFilterMode& mip);
	bool IsCompressed(fury::TextureFormat format);
	unsigned int BlockEdge(fury::TextureFormat format);
	unsigned int BytesPerBlock(fury::TextureFormat format);
	fury::TextureFormat ExpandTo4Channels(fury::TextureFormat format);
}

#endif
