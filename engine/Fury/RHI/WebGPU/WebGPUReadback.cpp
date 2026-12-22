#include "Fury/RHI/WebGPU/WebGPUResources.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "Fury/RHI/WebGPU/WebGPUEnumMap.h"

namespace fury
{
	namespace
	{
		WGPUBuffer CreateReadbackBuffer(webgpu::WgpuContext& context, size_t size)
		{
			WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
			desc.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
			desc.size = std::max<size_t>(4, (size + 3) & ~size_t(3));
			return wgpuDeviceCreateBuffer(context.Device, &desc);
		}

		bool MapReadback(webgpu::WgpuContext& context, WGPUBuffer buffer, size_t size,
			std::vector<unsigned char>& bytes)
		{
			WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
			callback.mode = WGPUCallbackMode_WaitAnyOnly;
			WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Error;
			callback.callback = [](WGPUMapAsyncStatus value, WGPUStringView, void* userdata1, void*)
			{
				*static_cast<WGPUMapAsyncStatus*>(userdata1) = value;
			};
			callback.userdata1 = &status;
			if (!webgpu::Wait(context.Instance, wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, size, callback))
				|| status != WGPUMapAsyncStatus_Success)
				return false;
			const auto* mapped = static_cast<const unsigned char*>(wgpuBufferGetConstMappedRange(buffer, 0, size));
			if (mapped == nullptr) return false;
			bytes.assign(mapped, mapped + size);
			wgpuBufferUnmap(buffer);
			return true;
		}

		bool ReadbackNative(webgpu::WgpuContext& context, WGPUTexture texture, TextureFormat format,
			unsigned int width, unsigned int height, unsigned int slices, RHIPixelData& out, unsigned int mipLevel = 0)
		{
			if (texture == nullptr || slices == 0 || WebGPUEnumMap::IsCompressed(format))
				return false;
			if (context.FrameActive)
				webgpu::EndFrame(context);
			const unsigned int outputBytesPerPixel = WebGPUEnumMap::BytesPerBlock(format);
			const unsigned int storageBytesPerPixel = WebGPUEnumMap::BytesPerBlock(WebGPUEnumMap::ExpandTo4Channels(format));
			const unsigned int rowPitch = (width * storageBytesPerPixel + 255) & ~255u;
			const size_t sliceBytes = static_cast<size_t>(rowPitch) * height;
			const size_t totalBytes = sliceBytes * slices;
			WGPUBuffer readback = CreateReadbackBuffer(context, totalBytes);
			WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
			WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(context.Device, &encoderDesc);
			for (unsigned int slice = 0; slice < slices; ++slice)
			{
				WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
				source.texture = texture;
				source.mipLevel = mipLevel;
				source.origin.z = slice;
				WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
				destination.buffer = readback;
				destination.layout.offset = sliceBytes * slice;
				destination.layout.bytesPerRow = rowPitch;
				destination.layout.rowsPerImage = height;
				const WGPUExtent3D extent = { width, height, 1 };
				wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &destination, &extent);
			}
			const bool submitted = webgpu::SubmitCommands(context, encoder);
			wgpuCommandEncoderRelease(encoder);
			std::vector<unsigned char> packed;
			const bool mapped = submitted && readback != nullptr && MapReadback(context, readback, totalBytes, packed);
			if (readback != nullptr) wgpuBufferRelease(readback);
			if (!mapped) return false;

			out.Width = static_cast<int>(width);
			out.Height = static_cast<int>(height);
			out.Depth = static_cast<int>(slices);
			out.Format = format;
			out.Pixels.resize(static_cast<size_t>(width) * height * outputBytesPerPixel * slices);
			for (unsigned int slice = 0; slice < slices; ++slice)
				for (unsigned int row = 0; row < height; ++row)
					for (unsigned int pixel = 0; pixel < width; ++pixel)
						std::memcpy(out.Pixels.data() + ((slice * height + row) * width + pixel) * outputBytesPerPixel,
							packed.data() + sliceBytes * slice + row * rowPitch + pixel * storageBytesPerPixel,
							outputBytesPerPixel);
			return true;
		}
	}

	bool ReadbackTexture(webgpu::WgpuContext& context, WebGPUTexture& texture, RHIPixelData& out, int mipLevel)
	{
		const auto& desc = texture.GetDesc();
		if (desc.Format == TextureFormat::DEPTH24_STENCIL8 || desc.Format == TextureFormat::DEPTH32F_STENCIL8)
			return false;
		const unsigned int slices = desc.Type == TextureType::TEXTURE_2D ? 1
			: (desc.Type == TextureType::TEXTURE_3D ? static_cast<unsigned int>(std::max(1, desc.Depth >> mipLevel))
				: static_cast<unsigned int>(desc.Depth));
		return ReadbackNative(context, texture.Get(), desc.Format, std::max(1, desc.Width >> mipLevel),
			std::max(1, desc.Height >> mipLevel), slices, out, static_cast<unsigned int>(mipLevel));
	}

	bool ReadbackBackbuffer(webgpu::WgpuContext& context, RHIPixelData& out)
	{
		WGPUTexture texture = context.Backbuffer != nullptr ? context.Backbuffer : context.LastPresented;
		if (texture == nullptr) return false;
		RHIPixelData native;
		if (!ReadbackNative(context, texture, TextureFormat::RGBA8,
			context.ConfiguredWidth, context.ConfiguredHeight, 1, native))
			return false;
		out = std::move(native);
		if (context.SurfaceFormat == WGPUTextureFormat_BGRA8Unorm)
			for (size_t i = 0; i + 3 < out.Pixels.size(); i += 4)
				std::swap(out.Pixels[i], out.Pixels[i + 2]);
		std::vector<unsigned char> flipped(out.Pixels.size());
		const size_t rowBytes = static_cast<size_t>(out.Width) * 4;
		for (int row = 0; row < out.Height; ++row)
			std::memcpy(flipped.data() + row * rowBytes,
				out.Pixels.data() + (out.Height - 1 - row) * rowBytes, rowBytes);
		out.Pixels = std::move(flipped);
		return true;
	}

	bool ReadbackBuffer(webgpu::WgpuContext& context, const RHIBufferReadbackRequest& request,
		RHIBufferReadbackResult& result)
	{
		if (request.Buffer == nullptr || request.Size == 0) return false;
		if (context.FrameActive) webgpu::EndFrame(context);
		auto* source = static_cast<WebGPUBuffer*>(request.Buffer.get());
		WGPUBuffer readback = CreateReadbackBuffer(context, request.Size);
		WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
		WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(context.Device, &encoderDesc);
		wgpuCommandEncoderCopyBufferToBuffer(encoder, source->Get(), request.Offset, readback, 0, request.Size);
		const bool submitted = webgpu::SubmitCommands(context, encoder);
		wgpuCommandEncoderRelease(encoder);
		const bool mapped = submitted && readback != nullptr && MapReadback(context, readback, request.Size, result.Bytes);
		if (readback != nullptr) wgpuBufferRelease(readback);
		result.FrameIndex = request.FrameIndex;
		return mapped;
	}
}
