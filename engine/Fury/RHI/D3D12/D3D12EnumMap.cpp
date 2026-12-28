#include "Fury/RHI/D3D12/D3D12EnumMap.h"

#if FURY_RHI_D3D12

namespace fury
{
	namespace D3D12EnumMap
	{
		D3D12_BLEND BlendModeSrc(BlendMode mode)
		{
			switch (mode)
			{
			case BlendMode::REPLACE: return D3D12_BLEND_ONE;
			case BlendMode::ADD: return D3D12_BLEND_ONE;
			case BlendMode::MULTIPLY: return D3D12_BLEND_DEST_COLOR;
			case BlendMode::ALPHA: return D3D12_BLEND_SRC_ALPHA;
			case BlendMode::ADDALPHA: return D3D12_BLEND_SRC_ALPHA;
			case BlendMode::PREMULALPHA: return D3D12_BLEND_ONE;
			case BlendMode::INVDESTALPHA: return D3D12_BLEND_ONE;
			case BlendMode::SUBTRACT: return D3D12_BLEND_ONE;
			case BlendMode::SUBTRACTALPHA: return D3D12_BLEND_SRC_ALPHA;
			}
			return D3D12_BLEND_ONE;
		}

		D3D12_BLEND BlendModeDest(BlendMode mode)
		{
			switch (mode)
			{
			case BlendMode::REPLACE: return D3D12_BLEND_ZERO;
			case BlendMode::ADD: return D3D12_BLEND_ONE;
			case BlendMode::MULTIPLY: return D3D12_BLEND_ZERO;
			case BlendMode::ALPHA: return D3D12_BLEND_INV_SRC_ALPHA;
			case BlendMode::ADDALPHA: return D3D12_BLEND_ONE;
			case BlendMode::PREMULALPHA: return D3D12_BLEND_INV_SRC_ALPHA;
			case BlendMode::INVDESTALPHA: return D3D12_BLEND_INV_DEST_ALPHA;
			case BlendMode::SUBTRACT: return D3D12_BLEND_ONE;
			case BlendMode::SUBTRACTALPHA: return D3D12_BLEND_ONE;
			}
			return D3D12_BLEND_ZERO;
		}

		D3D12_BLEND_OP BlendModeOp(BlendMode mode)
		{
			switch (mode)
			{
			case BlendMode::SUBTRACT:
			case BlendMode::SUBTRACTALPHA:
				return D3D12_BLEND_OP_REV_SUBTRACT;
			default:
				return D3D12_BLEND_OP_ADD;
			}
		}

		bool BlendEnabled(BlendMode mode)
		{
			return mode != BlendMode::REPLACE;
		}

		D3D12_COMPARISON_FUNC Compare(CompareMode mode)
		{
			switch (mode)
			{
			case CompareMode::LESS: return D3D12_COMPARISON_FUNC_LESS;
			case CompareMode::GREATER: return D3D12_COMPARISON_FUNC_GREATER;
			case CompareMode::EQUAL: return D3D12_COMPARISON_FUNC_EQUAL;
			case CompareMode::ALWAYS: return D3D12_COMPARISON_FUNC_ALWAYS;
			case CompareMode::LEQUAL: return D3D12_COMPARISON_FUNC_LESS_EQUAL;
			case CompareMode::GEQUAL: return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
			case CompareMode::NOTEQUAL: return D3D12_COMPARISON_FUNC_NOT_EQUAL;
			}
			return D3D12_COMPARISON_FUNC_LESS;
		}

		D3D12_CULL_MODE Cull(CullMode mode)
		{
			switch (mode)
			{
			case CullMode::FRONT: return D3D12_CULL_MODE_FRONT;
			case CullMode::BACK: return D3D12_CULL_MODE_BACK;
			case CullMode::NONE: return D3D12_CULL_MODE_NONE;
			}
			return D3D12_CULL_MODE_BACK;
		}

		D3D12_PRIMITIVE_TOPOLOGY Primitive(RHIPrimitiveMode mode)
		{
			switch (mode)
			{
			case RHIPrimitiveMode::TRIANGLES: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
			case RHIPrimitiveMode::LINES: return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
			case RHIPrimitiveMode::LINE_STRIP:
			case RHIPrimitiveMode::LINE_LOOP:
				return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
			}
			return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
		}

		D3D12_PRIMITIVE_TOPOLOGY_TYPE PrimitiveType(RHIPrimitiveMode mode)
		{
			return mode == RHIPrimitiveMode::TRIANGLES
				? D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE : D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
		}

		D3D12_FILL_MODE Fill(RHIFillMode mode)
		{
			return mode == RHIFillMode::WIREFRAME ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
		}

		DXGI_FORMAT VertexFormat(RHIVertexFormat format)
		{
			switch (format)
			{
			case RHIVertexFormat::FLOAT: return DXGI_FORMAT_R32_FLOAT;
			case RHIVertexFormat::FLOAT2: return DXGI_FORMAT_R32G32_FLOAT;
			case RHIVertexFormat::FLOAT3: return DXGI_FORMAT_R32G32B32_FLOAT;
			case RHIVertexFormat::FLOAT4: return DXGI_FORMAT_R32G32B32A32_FLOAT;
			case RHIVertexFormat::INT4: return DXGI_FORMAT_R32G32B32A32_SINT;
			case RHIVertexFormat::UINT4: return DXGI_FORMAT_R32G32B32A32_UINT;
			}
			return DXGI_FORMAT_R32G32B32_FLOAT;
		}

		DXGI_FORMAT IndexFormat(bool index32)
		{
			return index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
		}

		D3D12_RESOURCE_DIMENSION TextureDimension(TextureType type)
		{
			switch (type)
			{
			case TextureType::TEXTURE_1D: return D3D12_RESOURCE_DIMENSION_TEXTURE1D;
			case TextureType::TEXTURE_3D: return D3D12_RESOURCE_DIMENSION_TEXTURE3D;
			default: return D3D12_RESOURCE_DIMENSION_TEXTURE2D;
			}
		}

		D3D12_SRV_DIMENSION TextureViewDimension(TextureType type)
		{
			switch (type)
			{
			case TextureType::TEXTURE_1D: return D3D12_SRV_DIMENSION_TEXTURE1D;
			case TextureType::TEXTURE_2D_ARRAY: return D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
			case TextureType::TEXTURE_CUBE_MAP: return D3D12_SRV_DIMENSION_TEXTURECUBE;
			case TextureType::TEXTURE_3D: return D3D12_SRV_DIMENSION_TEXTURE3D;
			default: return D3D12_SRV_DIMENSION_TEXTURE2D;
			}
		}

		DXGI_FORMAT PixelFormat(TextureFormat format)
		{
			switch (format)
			{
			case TextureFormat::R8: return DXGI_FORMAT_R8_UNORM;
			case TextureFormat::R16: return DXGI_FORMAT_R16_UNORM;
			case TextureFormat::R16F: return DXGI_FORMAT_R16_FLOAT;
			case TextureFormat::R32F: return DXGI_FORMAT_R32_FLOAT;
			case TextureFormat::R32UI: return DXGI_FORMAT_R32_UINT;
			case TextureFormat::RG8: return DXGI_FORMAT_R8G8_UNORM;
			case TextureFormat::RG16: return DXGI_FORMAT_R16G16_UNORM;
			case TextureFormat::RG16F: return DXGI_FORMAT_R16G16_FLOAT;
			case TextureFormat::RG32F: return DXGI_FORMAT_R32G32_FLOAT;
			case TextureFormat::RGB8: return DXGI_FORMAT_R8G8B8A8_UNORM;
			case TextureFormat::RGB16: return DXGI_FORMAT_R16G16B16A16_UNORM;
			case TextureFormat::RGB16F: return DXGI_FORMAT_R16G16B16A16_FLOAT;
			case TextureFormat::RGB32F: return DXGI_FORMAT_R32G32B32A32_FLOAT;
			case TextureFormat::RGBA8: return DXGI_FORMAT_R8G8B8A8_UNORM;
			case TextureFormat::RGBA16: return DXGI_FORMAT_R16G16B16A16_UNORM;
			case TextureFormat::RGBA16F: return DXGI_FORMAT_R16G16B16A16_FLOAT;
			case TextureFormat::RGBA32F: return DXGI_FORMAT_R32G32B32A32_FLOAT;
			case TextureFormat::SRGB:
			case TextureFormat::SRGB8:
			case TextureFormat::SRGB_ALPHA:
			case TextureFormat::SRGB8_ALPHA8: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
			case TextureFormat::DEPTH16: return DXGI_FORMAT_D16_UNORM;
			case TextureFormat::DEPTH24:
			case TextureFormat::DEPTH32F: return DXGI_FORMAT_D32_FLOAT;
			case TextureFormat::DEPTH32F_STENCIL8: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
			case TextureFormat::DEPTH24_STENCIL8: return DXGI_FORMAT_D24_UNORM_S8_UINT;
			case TextureFormat::BC1_UNORM: return DXGI_FORMAT_BC1_UNORM;
			case TextureFormat::BC1_SRGB: return DXGI_FORMAT_BC1_UNORM_SRGB;
			case TextureFormat::BC3_UNORM: return DXGI_FORMAT_BC3_UNORM;
			case TextureFormat::BC3_SRGB: return DXGI_FORMAT_BC3_UNORM_SRGB;
			case TextureFormat::BC5_UNORM: return DXGI_FORMAT_BC5_UNORM;
			case TextureFormat::BC6H_UF: return DXGI_FORMAT_BC6H_UF16;
			case TextureFormat::BC7_UNORM: return DXGI_FORMAT_BC7_UNORM;
			case TextureFormat::BC7_SRGB: return DXGI_FORMAT_BC7_UNORM_SRGB;
			default: return DXGI_FORMAT_UNKNOWN;
			}
		}

		DXGI_FORMAT ResourceFormat(TextureFormat format)
		{
			switch (format)
			{
			case TextureFormat::DEPTH16: return DXGI_FORMAT_R16_TYPELESS;
			case TextureFormat::DEPTH24:
			case TextureFormat::DEPTH32F: return DXGI_FORMAT_R32_TYPELESS;
			case TextureFormat::DEPTH32F_STENCIL8: return DXGI_FORMAT_R32G8X24_TYPELESS;
			case TextureFormat::DEPTH24_STENCIL8: return DXGI_FORMAT_R24G8_TYPELESS;
			default: return PixelFormat(format);
			}
		}

		DXGI_FORMAT ShaderResourceFormat(TextureFormat format)
		{
			switch (format)
			{
			case TextureFormat::DEPTH16: return DXGI_FORMAT_R16_UNORM;
			case TextureFormat::DEPTH24:
			case TextureFormat::DEPTH32F: return DXGI_FORMAT_R32_FLOAT;
			case TextureFormat::DEPTH32F_STENCIL8: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
			case TextureFormat::DEPTH24_STENCIL8: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
			default: return PixelFormat(format);
			}
		}

		TextureFormat ExpandTo4Channels(TextureFormat format)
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

		bool IsDepthFormat(TextureFormat format)
		{
			switch (format)
			{
			case TextureFormat::DEPTH16:
			case TextureFormat::DEPTH24:
			case TextureFormat::DEPTH32F:
			case TextureFormat::DEPTH32F_STENCIL8:
			case TextureFormat::DEPTH24_STENCIL8:
				return true;
			default:
				return false;
			}
		}

		bool IsStencilFormat(TextureFormat format)
		{
			return format == TextureFormat::DEPTH32F_STENCIL8 || format == TextureFormat::DEPTH24_STENCIL8;
		}

		unsigned int BytesPerBlock(TextureFormat format)
		{
			switch (format)
			{
			case TextureFormat::R8: return 1;
			case TextureFormat::R16:
			case TextureFormat::R16F: return 2;
			case TextureFormat::R32F:
			case TextureFormat::R32UI:
			case TextureFormat::DEPTH24:
			case TextureFormat::DEPTH32F:
			case TextureFormat::DEPTH24_STENCIL8: return 4;
			case TextureFormat::DEPTH16: return 2;
			case TextureFormat::DEPTH32F_STENCIL8: return 8;
			case TextureFormat::RG8: return 2;
			case TextureFormat::RG16:
			case TextureFormat::RG16F: return 4;
			case TextureFormat::RG32F: return 8;
			case TextureFormat::RGB8: return 3;
			case TextureFormat::RGB16:
			case TextureFormat::RGB16F: return 6;
			case TextureFormat::RGB32F: return 12;
			case TextureFormat::SRGB:
			case TextureFormat::SRGB8: return 3;
			case TextureFormat::SRGB_ALPHA:
			case TextureFormat::SRGB8_ALPHA8: return 4;
			case TextureFormat::RGBA8: return 4;
			case TextureFormat::RGBA16:
			case TextureFormat::RGBA16F: return 8;
			case TextureFormat::RGBA32F: return 16;
			case TextureFormat::BC1_UNORM:
			case TextureFormat::BC1_SRGB: return 8;
			case TextureFormat::BC3_UNORM:
			case TextureFormat::BC3_SRGB:
			case TextureFormat::BC5_UNORM:
			case TextureFormat::BC6H_UF:
			case TextureFormat::BC7_UNORM:
			case TextureFormat::BC7_SRGB: return 16;
			default: return 0;
			}
		}

		unsigned int BlockEdge(TextureFormat format)
		{
			switch (format)
			{
			case TextureFormat::BC1_UNORM:
			case TextureFormat::BC1_SRGB:
			case TextureFormat::BC3_UNORM:
			case TextureFormat::BC3_SRGB:
			case TextureFormat::BC5_UNORM:
			case TextureFormat::BC6H_UF:
			case TextureFormat::BC7_UNORM:
			case TextureFormat::BC7_SRGB:
				return 4;
			default:
				return 1;
			}
		}

		D3D12_FILTER SamplerFilter(FilterMode mode, bool comparison)
		{
			switch (mode)
			{
			case FilterMode::NEAREST:
			case FilterMode::NEAREST_MIPMAP_NEAREST:
				return comparison ? D3D12_FILTER_COMPARISON_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_POINT;
			case FilterMode::NEAREST_MIPMAP_LINEAR:
				return comparison ? D3D12_FILTER_COMPARISON_MIN_MAG_POINT_MIP_LINEAR : D3D12_FILTER_MIN_MAG_POINT_MIP_LINEAR;
			case FilterMode::LINEAR:
			case FilterMode::LINEAR_MIPMAP_NEAREST:
				return comparison ? D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
			case FilterMode::LINEAR_MIPMAP_LINEAR:
				return comparison ? D3D12_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
			}
			return comparison ? D3D12_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
		}

		D3D12_TEXTURE_ADDRESS_MODE SamplerWrap(WrapMode mode)
		{
			switch (mode)
			{
			case WrapMode::REPEAT: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
			case WrapMode::MIRRORED_REPEAT: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
			case WrapMode::CLAMP_TO_EDGE: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			case WrapMode::CLAMP_TO_BORDER: return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
			}
			return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		}

		D3D12_RESOURCE_FLAGS BufferResourceFlags(const RHIBufferDesc &desc)
		{
			return desc.Type == RHIBufferType::STORAGE || (desc.UsageFlags & RHI_BUFFER_STORAGE) != 0
				? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
		}

		D3D12_RESOURCE_STATES BufferState(const RHIBufferDesc &desc)
		{
			const bool storage = desc.Type == RHIBufferType::STORAGE || (desc.UsageFlags & RHI_BUFFER_STORAGE) != 0;
			const bool meshRead = desc.Type != RHIBufferType::STORAGE;
			const bool indirect = (desc.UsageFlags & RHI_BUFFER_INDIRECT) != 0;
			const bool transferSource = (desc.UsageFlags & RHI_BUFFER_TRANSFER_SRC) != 0;
			if (storage && !meshRead && !indirect && !transferSource)
				return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

			D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
			switch (desc.Type)
			{
			case RHIBufferType::VERTEX:
			case RHIBufferType::UNIFORM:
				state |= D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
				break;
			case RHIBufferType::INDEX:
				state |= D3D12_RESOURCE_STATE_INDEX_BUFFER;
				break;
			default:
				break;
			}
			if (storage)
				state |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
			if (indirect) state |= D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
			if (transferSource) state |= D3D12_RESOURCE_STATE_COPY_SOURCE;
			return state;
		}
	}
}

#endif // FURY_RHI_D3D12
