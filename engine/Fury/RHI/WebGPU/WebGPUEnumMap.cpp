#include "Fury/RHI/WebGPU/WebGPUEnumMap.h"

#include "Fury/EnumUtil.h"

namespace fury::WebGPUEnumMap
{
	WGPUTextureFormat TextureFormat(fury::TextureFormat format)
	{
		using F = fury::TextureFormat;
		switch (format)
		{
		case F::R8: return WGPUTextureFormat_R8Unorm;
		case F::R16: return WGPUTextureFormat_R16Unorm;
		case F::R16F: return WGPUTextureFormat_R16Float;
		case F::R32F: return WGPUTextureFormat_R32Float;
		case F::R32UI: return WGPUTextureFormat_R32Uint;
		case F::RG8: return WGPUTextureFormat_RG8Unorm;
		case F::RG16: return WGPUTextureFormat_RG16Unorm;
		case F::RG16F: return WGPUTextureFormat_RG16Float;
		case F::RG32F: return WGPUTextureFormat_RG32Float;
		case F::RGB8: return WGPUTextureFormat_RGBA8Unorm;
		case F::RGB16: return WGPUTextureFormat_RGBA16Unorm;
		case F::RGB16F: return WGPUTextureFormat_RGBA16Float;
		case F::RGB32F: return WGPUTextureFormat_RGBA32Float;
		case F::RGBA8: return WGPUTextureFormat_RGBA8Unorm;
		case F::RGBA16: return WGPUTextureFormat_RGBA16Unorm;
		case F::RGBA16F: return WGPUTextureFormat_RGBA16Float;
		case F::RGBA32F: return WGPUTextureFormat_RGBA32Float;
		case F::SRGB:
		case F::SRGB8:
		case F::SRGB_ALPHA:
		case F::SRGB8_ALPHA8: return WGPUTextureFormat_RGBA8UnormSrgb;
		case F::DEPTH16: return WGPUTextureFormat_Depth16Unorm;
		case F::DEPTH24:
		case F::DEPTH32F: return WGPUTextureFormat_Depth32Float;
		case F::DEPTH32F_STENCIL8:
		case F::DEPTH24_STENCIL8: return WGPUTextureFormat_Depth32FloatStencil8;
		case F::BC1_UNORM: return WGPUTextureFormat_BC1RGBAUnorm;
		case F::BC1_SRGB: return WGPUTextureFormat_BC1RGBAUnormSrgb;
		case F::BC3_UNORM: return WGPUTextureFormat_BC3RGBAUnorm;
		case F::BC3_SRGB: return WGPUTextureFormat_BC3RGBAUnormSrgb;
		case F::BC5_UNORM: return WGPUTextureFormat_BC5RGUnorm;
		case F::BC6H_UF: return WGPUTextureFormat_BC6HRGBUfloat;
		case F::BC7_UNORM: return WGPUTextureFormat_BC7RGBAUnorm;
		case F::BC7_SRGB: return WGPUTextureFormat_BC7RGBAUnormSrgb;
		default: return WGPUTextureFormat_Undefined;
		}
	}

	WGPUTextureDimension TextureDimension(TextureType type)
	{
		switch (type)
		{
		case TextureType::TEXTURE_1D: return WGPUTextureDimension_1D;
		case TextureType::TEXTURE_3D: return WGPUTextureDimension_3D;
		default: return WGPUTextureDimension_2D;
		}
	}

	WGPUTextureViewDimension TextureViewDimension(TextureType type)
	{
		switch (type)
		{
		case TextureType::TEXTURE_1D: return WGPUTextureViewDimension_1D;
		case TextureType::TEXTURE_2D_ARRAY: return WGPUTextureViewDimension_2DArray;
		case TextureType::TEXTURE_CUBE_MAP: return WGPUTextureViewDimension_Cube;
		case TextureType::TEXTURE_3D: return WGPUTextureViewDimension_3D;
		default: return WGPUTextureViewDimension_2D;
		}
	}

	WGPUBufferUsage BufferUsage(const RHIBufferDesc& desc)
	{
		WGPUBufferUsage usage = WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
		switch (desc.Type)
		{
		case RHIBufferType::VERTEX: return usage | WGPUBufferUsage_Vertex;
		case RHIBufferType::INDEX: return usage | WGPUBufferUsage_Index;
		case RHIBufferType::UNIFORM: return usage | WGPUBufferUsage_Uniform;
		case RHIBufferType::STORAGE: return usage | WGPUBufferUsage_Storage;
		}
		return usage;
	}

	WGPUAddressMode AddressMode(WrapMode mode)
	{
		switch (mode)
		{
		case WrapMode::REPEAT: return WGPUAddressMode_Repeat;
		case WrapMode::MIRRORED_REPEAT: return WGPUAddressMode_MirrorRepeat;
		default: return WGPUAddressMode_ClampToEdge;
		}
	}

	void SamplerFilters(FilterMode mode, WGPUFilterMode& mag, WGPUFilterMode& min, WGPUMipmapFilterMode& mip)
	{
		switch (mode)
		{
		case FilterMode::NEAREST:
			mag = WGPUFilterMode_Nearest; min = WGPUFilterMode_Nearest; mip = WGPUMipmapFilterMode_Nearest; break;
		case FilterMode::NEAREST_MIPMAP_NEAREST:
			mag = WGPUFilterMode_Nearest; min = WGPUFilterMode_Nearest; mip = WGPUMipmapFilterMode_Nearest; break;
		case FilterMode::NEAREST_MIPMAP_LINEAR:
			mag = WGPUFilterMode_Nearest; min = WGPUFilterMode_Nearest; mip = WGPUMipmapFilterMode_Linear; break;
		case FilterMode::LINEAR_MIPMAP_NEAREST:
			mag = WGPUFilterMode_Linear; min = WGPUFilterMode_Linear; mip = WGPUMipmapFilterMode_Nearest; break;
		case FilterMode::LINEAR_MIPMAP_LINEAR:
			mag = WGPUFilterMode_Linear; min = WGPUFilterMode_Linear; mip = WGPUMipmapFilterMode_Linear; break;
		default:
			mag = WGPUFilterMode_Linear; min = WGPUFilterMode_Linear; mip = WGPUMipmapFilterMode_Linear; break;
		}
	}

	bool IsCompressed(fury::TextureFormat format)
	{
		return EnumUtil::TextureFormatIsCompressed(format);
	}

	unsigned int BlockEdge(fury::TextureFormat format)
	{
		return IsCompressed(format) ? 4 : 1;
	}

	unsigned int BytesPerBlock(fury::TextureFormat format)
	{
		switch (format)
		{
		case TextureFormat::DEPTH24: return 4;
		case TextureFormat::BC1_UNORM:
		case TextureFormat::BC1_SRGB: return 8;
		case TextureFormat::BC3_UNORM:
		case TextureFormat::BC3_SRGB:
		case TextureFormat::BC5_UNORM:
		case TextureFormat::BC6H_UF:
		case TextureFormat::BC7_UNORM:
		case TextureFormat::BC7_SRGB: return 16;
		default: return EnumUtil::TextureBitPerPixel(format) / 8;
		}
	}

	fury::TextureFormat ExpandTo4Channels(fury::TextureFormat format)
	{
		switch (format)
		{
		case TextureFormat::RGB8: return TextureFormat::RGBA8;
		case TextureFormat::RGB16: return TextureFormat::RGBA16;
		case TextureFormat::RGB16F: return TextureFormat::RGBA16F;
		case TextureFormat::RGB32F: return TextureFormat::RGBA32F;
		case TextureFormat::SRGB: return TextureFormat::SRGB_ALPHA;
		case TextureFormat::SRGB8: return TextureFormat::SRGB8_ALPHA8;
		default: return format;
		}
	}
}
