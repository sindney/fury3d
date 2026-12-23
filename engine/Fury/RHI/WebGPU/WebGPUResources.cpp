#include "Fury/RHI/WebGPU/WebGPUResources.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "Fury/Log.h"
#include "Fury/EnumUtil.h"
#include "Fury/RHI/WebGPU/WebGPUEnumMap.h"

namespace fury
{
	namespace
	{
		WGPUStringView View(const std::string& text)
		{
			return { text.data(), text.size() };
		}

		bool IsDepth(TextureFormat format)
		{
			return format == TextureFormat::DEPTH16 || format == TextureFormat::DEPTH24
				|| format == TextureFormat::DEPTH32F || format == TextureFormat::DEPTH32F_STENCIL8
				|| format == TextureFormat::DEPTH24_STENCIL8;
		}

		unsigned short FloatToHalf(float value)
		{
			uint32_t bits;
			std::memcpy(&bits, &value, sizeof(bits));
			const uint32_t sign = (bits >> 16) & 0x8000;
			uint32_t exponent = ((bits >> 23) & 0xFF) - 127 + 15;
			uint32_t mantissa = bits & 0x7FFFFF;
			if (exponent <= 0)
			{
				if (exponent < -10) return static_cast<unsigned short>(sign);
				mantissa = (mantissa | 0x800000) >> (1 - exponent);
				return static_cast<unsigned short>(sign | ((mantissa + 0x1000) >> 13));
			}
			if (exponent >= 31)
			{
				if (mantissa == 0) return static_cast<unsigned short>(sign | 0x7C00);
				return static_cast<unsigned short>(sign | 0x7C00 | (mantissa >> 13) | 1);
			}
			return static_cast<unsigned short>(sign | (exponent << 10) | ((mantissa + 0x1000) >> 13));
		}
	}

	WGPUSampler CreateSampler(webgpu::WgpuContext& context, const RHISamplerDesc& desc, bool depthTexture)
	{
		if (desc.Wrap == WrapMode::CLAMP_TO_BORDER && !desc.ShadowCompare && !depthTexture)
		{
			FURYE << "WebGPU clamp-to-border is only supported through shadow sampling helpers";
			return nullptr;
		}
		WGPUSamplerDescriptor descW = WGPU_SAMPLER_DESCRIPTOR_INIT;
		descW.addressModeU = WebGPUEnumMap::AddressMode(desc.Wrap);
		descW.addressModeV = descW.addressModeU;
		descW.addressModeW = descW.addressModeU;
		WebGPUEnumMap::SamplerFilters(desc.Filter, descW.magFilter, descW.minFilter, descW.mipmapFilter);
		descW.lodMinClamp = static_cast<float>(desc.BaseMipLevel);
		descW.lodMaxClamp = desc.MaxMipLevel >= 0 ? static_cast<float>(desc.MaxMipLevel) : 32.0f;
		descW.compare = desc.ShadowCompare ? WGPUCompareFunction_LessEqual : WGPUCompareFunction_Undefined;
		return wgpuDeviceCreateSampler(context.Device, &descW);
	}

	WebGPUTexture::WebGPUTexture(webgpu::WgpuContext& context, const RHITextureDesc& desc,
		WGPUTexture texture, WGPUTextureView view, WGPUSampler sampler)
		: m_Context(&context), m_Desc(desc), m_Texture(texture), m_View(view), m_Sampler(sampler)
	{
		if (m_Desc.Type == TextureType::TEXTURE_CUBE_MAP) m_Desc.Depth = 6;
	}

	WebGPUTexture::~WebGPUTexture()
	{
		const uint64_t serial = m_Context->SubmittedSerial;
		WGPUTextureView view = m_View;
		WGPUSampler sampler = m_Sampler;
		WGPUSampler nonFiltering = m_NonFilteringSampler;
		WGPUTexture texture = m_Texture;
		webgpu::DeferRetirement(*m_Context, serial, [view, sampler, nonFiltering, texture]() {
			if (view != nullptr) wgpuTextureViewRelease(view);
			if (sampler != nullptr) wgpuSamplerRelease(sampler);
			if (nonFiltering != nullptr) wgpuSamplerRelease(nonFiltering);
			if (texture != nullptr)
			{
				wgpuTextureDestroy(texture);
				wgpuTextureRelease(texture);
			}
		});
	}

	WGPUTextureView WebGPUTexture::CreateView(int mipLevel, int layer) const
	{
		WGPUTextureViewDescriptor desc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
		desc.dimension = WebGPUEnumMap::TextureViewDimension(m_Desc.Type);
		if (mipLevel >= 0)
		{
			desc.baseMipLevel = static_cast<uint32_t>(mipLevel);
			desc.mipLevelCount = 1;
		}
		if (layer >= 0)
		{
			desc.baseArrayLayer = static_cast<uint32_t>(layer);
			desc.arrayLayerCount = 1;
			if (m_Desc.Type != TextureType::TEXTURE_3D)
				desc.dimension = WGPUTextureViewDimension_2D;
		}
		return wgpuTextureCreateView(m_Texture, &desc);
	}

	WGPUSampler WebGPUTexture::GetNonFilteringSampler()
	{
		if (m_NonFilteringSampler == nullptr)
		{
			RHISamplerDesc desc = m_Desc.Sampler;
			desc.Filter = FilterMode::NEAREST;
			m_NonFilteringSampler = CreateSampler(*m_Context, desc, IsDepth(m_Desc.Format));
		}
		return m_NonFilteringSampler;
	}

	void WebGPUTexture::UpdateSampler(const RHISamplerDesc& sampler)
	{
		if (m_Sampler != nullptr) wgpuSamplerRelease(m_Sampler);
		if (m_NonFilteringSampler != nullptr) wgpuSamplerRelease(m_NonFilteringSampler);
		m_NonFilteringSampler = nullptr;
		m_Sampler = CreateSampler(*m_Context, sampler, IsDepth(m_Desc.Format));
		m_Desc.Sampler = sampler;
	}

	WebGPUBuffer::WebGPUBuffer(webgpu::WgpuContext& context, const RHIBufferDesc& desc, WGPUBuffer buffer)
		: m_Context(&context), m_Desc(desc), m_Buffer(buffer)
	{
	}

	WebGPUBuffer::~WebGPUBuffer()
	{
		const uint64_t serial = m_Context->SubmittedSerial;
		WGPUBuffer buffer = m_Buffer;
		webgpu::DeferRetirement(*m_Context, serial, [buffer]() {
			if (buffer != nullptr)
			{
				wgpuBufferDestroy(buffer);
				wgpuBufferRelease(buffer);
			}
		});
	}

	void WebGPUBuffer::Replace(WGPUBuffer buffer, size_t size)
	{
		m_Buffer = buffer;
		m_Desc.Size = size;
	}

	std::shared_ptr<WebGPUTexture> CreateTexture(webgpu::WgpuContext& context, const RHITextureDesc& desc)
	{
		const WGPUTextureFormat format = WebGPUEnumMap::TextureFormat(desc.Format);
		if (format == WGPUTextureFormat_Undefined || desc.Width <= 0 || desc.Height <= 0)
			return nullptr;
		if (WebGPUEnumMap::IsCompressed(desc.Format) && !context.TextureCompressionBC)
		{
			FURYE << desc.Name << ": BC texture compression is unavailable on this WebGPU adapter";
			return nullptr;
		}
		if ((desc.Format == TextureFormat::DEPTH32F_STENCIL8 || desc.Format == TextureFormat::DEPTH24_STENCIL8)
			&& !context.Depth32FloatStencil8)
		{
			FURYE << desc.Name << ": Depth32FloatStencil8 is unavailable on this WebGPU adapter";
			return nullptr;
		}
		if (WebGPUEnumMap::IsCompressed(desc.Format) && desc.RenderTarget)
			return nullptr;
		WGPUTextureDescriptor native = WGPU_TEXTURE_DESCRIPTOR_INIT;
		native.label = View(desc.Name);
		native.dimension = WebGPUEnumMap::TextureDimension(desc.Type);
		const unsigned int blockEdge = WebGPUEnumMap::BlockEdge(desc.Format);
		native.size = { ((static_cast<uint32_t>(desc.Width) + blockEdge - 1) / blockEdge) * blockEdge,
			((static_cast<uint32_t>(desc.Height) + blockEdge - 1) / blockEdge) * blockEdge, 1 };
		switch (desc.Type)
		{
		case TextureType::TEXTURE_2D_ARRAY: native.size.depthOrArrayLayers = static_cast<uint32_t>(desc.Depth); break;
		case TextureType::TEXTURE_CUBE_MAP: native.size.depthOrArrayLayers = 6; break;
		case TextureType::TEXTURE_3D: native.size.depthOrArrayLayers = static_cast<uint32_t>(desc.Depth); break;
		default: break;
		}
		if (native.size.depthOrArrayLayers == 0) return nullptr;
		native.format = format;
		native.mipLevelCount = static_cast<uint32_t>(std::max(1, desc.MipLevels));
		native.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst | WGPUTextureUsage_CopySrc;
		if (!WebGPUEnumMap::IsCompressed(desc.Format))
			native.usage |= WGPUTextureUsage_RenderAttachment;
		WGPUTexture texture = wgpuDeviceCreateTexture(context.Device, &native);
		WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
		if (desc.Type == TextureType::TEXTURE_CUBE_MAP) viewDesc.dimension = WGPUTextureViewDimension_Cube;
		WGPUTextureView view = texture != nullptr
			? wgpuTextureCreateView(texture, desc.Type == TextureType::TEXTURE_CUBE_MAP ? &viewDesc : nullptr) : nullptr;
		WGPUSampler sampler = CreateSampler(context, desc.Sampler, IsDepth(desc.Format));
		if (texture == nullptr || view == nullptr || sampler == nullptr)
		{
			if (view != nullptr) wgpuTextureViewRelease(view);
			if (texture != nullptr) wgpuTextureRelease(texture);
			if (sampler != nullptr) wgpuSamplerRelease(sampler);
			return nullptr;
		}
		return std::make_shared<WebGPUTexture>(context, desc, texture, view, sampler);
	}

	std::shared_ptr<WebGPUBuffer> CreateBuffer(webgpu::WgpuContext& context, const RHIBufferDesc& desc,
		const void* initialData)
	{
		if ((desc.Size == 0 && desc.Usage != RHIBufferUsage::DYNAMIC) || desc.Type == RHIBufferType::STORAGE)
		{
			if (desc.Type == RHIBufferType::STORAGE)
				FURYW << desc.Name << ": storage buffers are unsupported on WebGPU";
			return nullptr;
		}
		WGPUBufferDescriptor native = WGPU_BUFFER_DESCRIPTOR_INIT;
		native.label = View(desc.Name);
		native.size = std::max<size_t>(4, (desc.Size + 3) & ~size_t(3));
		native.usage = WebGPUEnumMap::BufferUsage(desc);
		WGPUBuffer buffer = wgpuDeviceCreateBuffer(context.Device, &native);
		if (buffer != nullptr && initialData != nullptr)
			wgpuQueueWriteBuffer(context.Queue, buffer, 0, initialData, desc.Size);
		return buffer != nullptr ? std::make_shared<WebGPUBuffer>(context, desc, buffer) : nullptr;
	}

	void UpdateBuffer(webgpu::WgpuContext& context, WebGPUBuffer& buffer, const void* data, size_t size, size_t offset)
	{
		if (data == nullptr || size == 0 || (offset & 3) != 0)
			return;
		const auto& desc = buffer.GetDesc();
		if (desc.Usage != RHIBufferUsage::DYNAMIC)
		{
			if (offset + size > desc.Size)
			{
				FURYW << desc.Name << ": WebGPU buffer update exceeds allocation";
				return;
			}
			if ((size & 3) != 0)
			{
				std::vector<unsigned char> padded((size + 3) & ~size_t(3), 0);
				std::memcpy(padded.data(), data, size);
				wgpuQueueWriteBuffer(context.Queue, buffer.Get(), offset, padded.data(), padded.size());
			}
			else
				wgpuQueueWriteBuffer(context.Queue, buffer.Get(), offset, data, size);
			return;
		}

		const size_t newSize = std::max(desc.Size, offset + size);
		WGPUBufferDescriptor native = WGPU_BUFFER_DESCRIPTOR_INIT;
		native.label = View(desc.Name);
		native.size = std::max<size_t>(4, (newSize + 3) & ~size_t(3));
		native.usage = WebGPUEnumMap::BufferUsage(desc);
		WGPUBuffer replacement = wgpuDeviceCreateBuffer(context.Device, &native);
		if (replacement == nullptr) return;
		WGPUBuffer previous = buffer.Get();
		if (previous != nullptr && desc.Size > 0)
		{
			if (context.FrameEncoder != nullptr)
				wgpuCommandEncoderCopyBufferToBuffer(context.FrameEncoder, previous, 0, replacement, 0, desc.Size);
			else
			{
				WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
				WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(context.Device, &encoderDesc);
				wgpuCommandEncoderCopyBufferToBuffer(encoder, previous, 0, replacement, 0, desc.Size);
				webgpu::SubmitCommands(context, encoder);
				wgpuCommandEncoderRelease(encoder);
			}
		}
		if (context.FrameEncoder != nullptr)
		{
			const size_t uploadSize = (size + 3) & ~size_t(3);
			WGPUBufferDescriptor uploadDesc = WGPU_BUFFER_DESCRIPTOR_INIT;
			uploadDesc.label = View(desc.Name);
			uploadDesc.size = std::max<size_t>(4, uploadSize);
			uploadDesc.usage = WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
			WGPUBuffer upload = wgpuDeviceCreateBuffer(context.Device, &uploadDesc);
			if (upload == nullptr) return;
			if ((size & 3) != 0)
			{
				std::vector<unsigned char> padded(uploadSize, 0);
				std::memcpy(padded.data(), data, size);
				wgpuQueueWriteBuffer(context.Queue, upload, 0, padded.data(), padded.size());
			}
			else
				wgpuQueueWriteBuffer(context.Queue, upload, 0, data, size);
			wgpuCommandEncoderCopyBufferToBuffer(context.FrameEncoder, upload, 0, replacement, offset, uploadSize);
			const uint64_t uploadSerial = context.SubmittedSerial + 1;
			webgpu::DeferRetirement(context, uploadSerial, [upload]() {
				wgpuBufferDestroy(upload);
				wgpuBufferRelease(upload);
			});
		}
		else if ((size & 3) != 0)
		{
			std::vector<unsigned char> padded((size + 3) & ~size_t(3), 0);
			std::memcpy(padded.data(), data, size);
			wgpuQueueWriteBuffer(context.Queue, replacement, offset, padded.data(), padded.size());
		}
		else
			wgpuQueueWriteBuffer(context.Queue, replacement, offset, data, size);
		const uint64_t serial = context.SubmittedSerial + (context.FrameEncoder != nullptr ? 1 : 0);
		buffer.Replace(replacement, newSize);
		webgpu::DeferRetirement(context, serial, [previous]() {
			if (previous != nullptr)
			{
				wgpuBufferDestroy(previous);
				wgpuBufferRelease(previous);
			}
		});
	}

	void UpdateTexture(webgpu::WgpuContext& context, WebGPUTexture& texture, const void* data, size_t size,
		int mipLevel, int layer)
	{
		if (data == nullptr || size == 0 || mipLevel < 0 || mipLevel >= texture.GetDesc().MipLevels)
			return;
		const auto& desc = texture.GetDesc();
		const TextureFormat storageFormat = WebGPUEnumMap::ExpandTo4Channels(desc.Format);
		const unsigned int width = std::max(1, desc.Width >> mipLevel);
		const unsigned int height = std::max(1, desc.Height >> mipLevel);
		const unsigned int depth = std::max(1, desc.Depth >> mipLevel);
		const unsigned int edge = WebGPUEnumMap::BlockEdge(desc.Format);
		const unsigned int sourceBytes = WebGPUEnumMap::BytesPerBlock(desc.Format);
		const unsigned int bytes = WebGPUEnumMap::BytesPerBlock(storageFormat);
		const size_t blocksX = (width + edge - 1) / edge;
		const size_t blocksY = (height + edge - 1) / edge;
		const size_t blocks = blocksX * blocksY;
		const size_t sourceImageBytes = blocks * sourceBytes;
		const size_t imageBytes = blocks * bytes;
		unsigned int slices = desc.Type == TextureType::TEXTURE_3D ? depth : (desc.Type == TextureType::TEXTURE_2D ? 1 : std::max(1, desc.Depth));
		if (layer >= 0) slices = 1;
		if (size < sourceImageBytes * slices)
		{
			FURYW << "WebGPU texture upload is too small: " << desc.Name;
			return;
		}
		std::vector<unsigned char> payload(imageBytes * slices);
		const unsigned char* source = static_cast<const unsigned char*>(data);
		if (storageFormat != desc.Format)
		{
			unsigned char* destination = payload.data();
			for (size_t block = 0; block < blocks * slices; ++block, source += sourceBytes, destination += bytes)
			{
				std::memcpy(destination, source, sourceBytes);
				if (storageFormat == TextureFormat::RGBA32F)
				{
					const float one = 1.0f;
					std::memcpy(destination + sourceBytes, &one, sizeof(one));
				}
				else if (storageFormat == TextureFormat::RGBA16F)
				{
					const unsigned short one = 0x3C00;
					std::memcpy(destination + sourceBytes, &one, sizeof(one));
				}
				else
					std::memset(destination + sourceBytes, 0xFF, bytes - sourceBytes);
			}
		}
		else
			std::memcpy(payload.data(), data, imageBytes * slices);

		size_t uploadSliceBytes = imageBytes;
		unsigned int bytesPerRow = static_cast<unsigned int>(blocksX * bytes);
#if PLATFORM_EMSCRIPTEN
		if (!EnumUtil::TextureFormatIsCompressed(desc.Format))
		{
			const unsigned int alignedBytesPerRow = (bytesPerRow + 255u) & ~255u;
			if (alignedBytesPerRow != bytesPerRow)
			{
				std::vector<unsigned char> aligned(static_cast<size_t>(alignedBytesPerRow) * blocksY * slices, 0);
				for (unsigned int slice = 0; slice < slices; ++slice)
					for (unsigned int row = 0; row < blocksY; ++row)
						std::memcpy(aligned.data() + (static_cast<size_t>(slice) * blocksY + row) * alignedBytesPerRow,
							payload.data() + (static_cast<size_t>(slice) * blocksY + row) * bytesPerRow, bytesPerRow);
				payload = std::move(aligned);
				bytesPerRow = alignedBytesPerRow;
				uploadSliceBytes = static_cast<size_t>(alignedBytesPerRow) * blocksY;
			}
		}
#endif

		for (unsigned int slice = 0; slice < slices; ++slice)
		{
			WGPUTexelCopyTextureInfo target = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
			target.texture = texture.Get();
			target.mipLevel = static_cast<uint32_t>(mipLevel);
			target.origin.z = layer >= 0 ? static_cast<uint32_t>(layer) : slice;
			WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
			layout.bytesPerRow = bytesPerRow;
			layout.rowsPerImage = static_cast<uint32_t>(blocksY);
			const WGPUExtent3D extent = { static_cast<uint32_t>(blocksX * edge), static_cast<uint32_t>(blocksY * edge), 1 };
			wgpuQueueWriteTexture(context.Queue, &target, payload.data() + uploadSliceBytes * slice,
				uploadSliceBytes, &layout, &extent);
		}
	}

	void UpdateTextureFloat32(webgpu::WgpuContext& context, WebGPUTexture& texture, const float* data,
		size_t componentCount, int mipLevel, int layer)
	{
		const auto& desc = texture.GetDesc();
		const bool half = desc.Format == TextureFormat::R16F || desc.Format == TextureFormat::RG16F
			|| desc.Format == TextureFormat::RGB16F || desc.Format == TextureFormat::RGBA16F;
		if (!half)
		{
			UpdateTexture(context, texture, data, componentCount * sizeof(float), mipLevel, layer);
			return;
		}
		const unsigned int width = std::max(1, desc.Width >> mipLevel);
		const unsigned int height = std::max(1, desc.Height >> mipLevel);
		const unsigned int slices = layer >= 0 ? 1 : (desc.Type == TextureType::TEXTURE_2D ? 1 : std::max(1, desc.Depth));
		const size_t channels = WebGPUEnumMap::BytesPerBlock(desc.Format) / 2;
		const size_t expected = static_cast<size_t>(width) * height * slices * channels;
		if (data == nullptr || componentCount < expected)
		{
			FURYW << "WebGPU float texture upload is too small: " << desc.Name;
			return;
		}
		std::vector<unsigned short> halfData(expected);
		for (size_t i = 0; i < expected; ++i)
			halfData[i] = FloatToHalf(data[i]);
		UpdateTexture(context, texture, halfData.data(), halfData.size() * sizeof(unsigned short), mipLevel, layer);
	}
}
