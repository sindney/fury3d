#include "Fury/RHI/WebGPU/WebGPUResources.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "Fury/RHI/WebGPU/WebGPUEnumMap.h"

namespace fury::webgpu
{
	struct WgpuReadbackMailbox
	{
		std::mutex Mutex;
		bool Accepting = true;
		std::uint64_t NextId = 1;
		std::unordered_map<std::uint64_t, RHIReadbackResult> Completed;
	};
}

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

		// Split the active frame around readback copies, then resume with a fresh encoder.
		struct FrameSplitGuard
		{
			webgpu::WgpuContext& Context;
			bool Split = false;

			explicit FrameSplitGuard(webgpu::WgpuContext& context) : Context(context)
			{
				if (Context.FrameActive) Split = webgpu::EndFrame(Context);
			}

			~FrameSplitGuard()
			{
				if (Split) webgpu::BeginFrame(Context);
			}
		};

		bool ReadbackNative(webgpu::WgpuContext& context, WGPUTexture texture, TextureFormat format,
			unsigned int width, unsigned int height, unsigned int slices, RHIPixelData& out, unsigned int mipLevel = 0)
		{
			if (texture == nullptr || slices == 0 || WebGPUEnumMap::IsCompressed(format))
				return false;
			FrameSplitGuard frameSplit(context);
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
		FrameSplitGuard frameSplit(context);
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

#if PLATFORM_EMSCRIPTEN
	namespace
	{
		struct AsyncReadback
		{
			std::uint64_t Id = 0;
			WGPUBuffer Staging = nullptr;
			size_t TotalBytes = 0;
			unsigned int RowPitch = 0;
			unsigned int Width = 0;
			unsigned int Height = 0;
			unsigned int Slices = 1;
			unsigned int OutputBytesPerPixel = 0;
			unsigned int StorageBytesPerPixel = 0;
			std::uint64_t FrameIndex = 0;
			TextureFormat Format = TextureFormat::UNKNOW;
			bool IsBuffer = false;
			bool Backbuffer = false;
			bool BGRA = false;
			std::weak_ptr<webgpu::WgpuReadbackMailbox> Mailbox;
		};

		void FinishAsyncReadback(AsyncReadback* state, WGPUMapAsyncStatus status, WGPUStringView message)
		{
			if (auto mailbox = state->Mailbox.lock())
			{
				std::lock_guard<std::mutex> lock(mailbox->Mutex);
				if (mailbox->Accepting)
				{
					RHIReadbackResult result;
					if (status != WGPUMapAsyncStatus_Success)
					{
						result.Error = "WebGPU readback map failed: " + webgpu::ToString(message);
					}
					else
					{
						const auto* packed = static_cast<const unsigned char*>(
							wgpuBufferGetConstMappedRange(state->Staging, 0, state->TotalBytes));
						if (packed == nullptr)
						{
							result.Error = "WebGPU readback returned no mapped bytes";
						}
						else if (state->IsBuffer)
						{
							result.Buffer.FrameIndex = state->FrameIndex;
							result.Buffer.Bytes.assign(packed, packed + state->TotalBytes);
						}
						else
						{
							result.Pixels.Width = static_cast<int>(state->Width);
							result.Pixels.Height = static_cast<int>(state->Height);
							result.Pixels.Depth = static_cast<int>(state->Slices);
							result.Pixels.Format = state->Format;
							const size_t sliceBytes = static_cast<size_t>(state->RowPitch) * state->Height;
							result.Pixels.Pixels.resize(static_cast<size_t>(state->Width) * state->Height
								* state->OutputBytesPerPixel * state->Slices);
							for (unsigned int slice = 0; slice < state->Slices; ++slice)
								for (unsigned int row = 0; row < state->Height; ++row)
									for (unsigned int pixel = 0; pixel < state->Width; ++pixel)
										std::memcpy(result.Pixels.Pixels.data()
											+ ((slice * state->Height + row) * state->Width + pixel) * state->OutputBytesPerPixel,
											packed + sliceBytes * slice + row * state->RowPitch + pixel * state->StorageBytesPerPixel,
											state->OutputBytesPerPixel);
							if (state->BGRA)
								for (size_t i = 0; i + 3 < result.Pixels.Pixels.size(); i += 4)
									std::swap(result.Pixels.Pixels[i], result.Pixels.Pixels[i + 2]);
							if (state->Backbuffer)
							{
								std::vector<unsigned char> flipped(result.Pixels.Pixels.size());
								const size_t rowBytes = static_cast<size_t>(state->Width) * state->OutputBytesPerPixel;
								for (unsigned int row = 0; row < state->Height; ++row)
									std::memcpy(flipped.data() + row * rowBytes,
										result.Pixels.Pixels.data() + (state->Height - 1 - row) * rowBytes, rowBytes);
								result.Pixels.Pixels = std::move(flipped);
							}
						}
					}
					mailbox->Completed.emplace(state->Id, std::move(result));
				}
			}
			if (status == WGPUMapAsyncStatus_Success) wgpuBufferUnmap(state->Staging);
			wgpuBufferDestroy(state->Staging);
			wgpuBufferRelease(state->Staging);
			delete state;
		}
	}

	std::uint64_t RequestReadback(webgpu::WgpuContext& context, const RHIReadbackRequest& request)
	{
		if (context.Readbacks == nullptr) context.Readbacks = std::make_shared<webgpu::WgpuReadbackMailbox>();
		auto mailbox = context.Readbacks;
		if (!mailbox->Accepting || context.DeviceLost) return 0;
		FrameSplitGuard frameSplit(context);

		auto* state = new AsyncReadback();
		state->Mailbox = mailbox;
		WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
		WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(context.Device, &encoderDesc);
		if (encoder == nullptr)
		{
			delete state;
			return 0;
		}

		if (request.Buffer.Buffer != nullptr)
		{
			const auto& sourceRequest = request.Buffer;
			if (sourceRequest.Size == 0)
			{
				wgpuCommandEncoderRelease(encoder);
				delete state;
				return 0;
			}
			state->IsBuffer = true;
			state->FrameIndex = sourceRequest.FrameIndex;
			state->TotalBytes = sourceRequest.Size;
			state->Staging = CreateReadbackBuffer(context, sourceRequest.Size);
			auto* source = static_cast<WebGPUBuffer*>(sourceRequest.Buffer.get());
			wgpuCommandEncoderCopyBufferToBuffer(encoder, source->Get(), sourceRequest.Offset,
				state->Staging, 0, sourceRequest.Size);
		}
		else
		{
			WGPUTexture source = nullptr;
			unsigned int mipLevel = 0;
			if (request.Backbuffer)
			{
				source = context.Backbuffer != nullptr ? context.Backbuffer : context.LastPresented;
				state->Backbuffer = true;
				state->BGRA = context.SurfaceFormat == WGPUTextureFormat_BGRA8Unorm;
				state->Width = context.ConfiguredWidth;
				state->Height = context.ConfiguredHeight;
				state->Format = TextureFormat::RGBA8;
			}
			else if (request.Texture != nullptr)
			{
				auto* texture = static_cast<WebGPUTexture*>(request.Texture.get());
				const auto& desc = texture->GetDesc();
				if (WebGPUEnumMap::IsCompressed(desc.Format)
					|| desc.Format == TextureFormat::DEPTH24_STENCIL8 || desc.Format == TextureFormat::DEPTH32F_STENCIL8)
				{
					wgpuCommandEncoderRelease(encoder);
					delete state;
					return 0;
				}
				source = texture->Get();
				state->Width = std::max(1, desc.Width >> mipLevel);
				state->Height = std::max(1, desc.Height >> mipLevel);
				state->Slices = desc.Type == TextureType::TEXTURE_2D ? 1
					: (desc.Type == TextureType::TEXTURE_3D ? static_cast<unsigned int>(std::max(1, desc.Depth)) : desc.Depth);
				state->Format = desc.Format;
			}
			if (source == nullptr || state->Width == 0 || state->Height == 0)
			{
				wgpuCommandEncoderRelease(encoder);
				delete state;
				return 0;
			}
			state->OutputBytesPerPixel = WebGPUEnumMap::BytesPerBlock(state->Format);
			state->StorageBytesPerPixel = WebGPUEnumMap::BytesPerBlock(WebGPUEnumMap::ExpandTo4Channels(state->Format));
			state->RowPitch = (state->Width * state->StorageBytesPerPixel + 255) & ~255u;
			state->TotalBytes = static_cast<size_t>(state->RowPitch) * state->Height * state->Slices;
			state->Staging = CreateReadbackBuffer(context, state->TotalBytes);
			for (unsigned int slice = 0; slice < state->Slices; ++slice)
			{
				WGPUTexelCopyTextureInfo copySource = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
				copySource.texture = source;
				copySource.mipLevel = mipLevel;
				copySource.origin.z = slice;
				WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
				destination.buffer = state->Staging;
				destination.layout.offset = static_cast<size_t>(state->RowPitch) * state->Height * slice;
				destination.layout.bytesPerRow = state->RowPitch;
				destination.layout.rowsPerImage = state->Height;
				const WGPUExtent3D extent = { state->Width, state->Height, 1 };
				wgpuCommandEncoderCopyTextureToBuffer(encoder, &copySource, &destination, &extent);
			}
		}
		if (state->Staging == nullptr || !webgpu::SubmitCommands(context, encoder))
		{
			wgpuCommandEncoderRelease(encoder);
			if (state->Staging != nullptr) wgpuBufferRelease(state->Staging);
			delete state;
			return 0;
		}
		wgpuCommandEncoderRelease(encoder);
		{
			std::lock_guard<std::mutex> lock(mailbox->Mutex);
			state->Id = mailbox->NextId++;
		}
		WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_AllowSpontaneous;
		callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView message, void* userdata1, void*)
		{
			FinishAsyncReadback(static_cast<AsyncReadback*>(userdata1), status, message);
		};
		callback.userdata1 = state;
		wgpuBufferMapAsync(state->Staging, WGPUMapMode_Read, 0, state->TotalBytes, callback);
		return state->Id;
	}

	bool TakeReadbackResult(webgpu::WgpuContext& context, std::uint64_t id, RHIReadbackResult& result)
	{
		if (context.Readbacks == nullptr) return false;
		wgpuInstanceProcessEvents(context.Instance);
		auto mailbox = context.Readbacks;
		std::lock_guard<std::mutex> lock(mailbox->Mutex);
		auto it = mailbox->Completed.find(id);
		if (it == mailbox->Completed.end()) return false;
		result = std::move(it->second);
		mailbox->Completed.erase(it);
		return true;
	}

	void CancelReadbacks(webgpu::WgpuContext& context)
	{
		if (context.Readbacks == nullptr) return;
		std::lock_guard<std::mutex> lock(context.Readbacks->Mutex);
		context.Readbacks->Accepting = false;
		context.Readbacks->Completed.clear();
	}
#else
	std::uint64_t RequestReadback(webgpu::WgpuContext&, const RHIReadbackRequest&) { return 0; }
	bool TakeReadbackResult(webgpu::WgpuContext&, std::uint64_t, RHIReadbackResult&) { return false; }
	void CancelReadbacks(webgpu::WgpuContext&) {}
#endif
}
