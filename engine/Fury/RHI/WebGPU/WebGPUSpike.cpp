#include "Fury/RHI/WebGPU/WebGPUSpike.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <webgpu/webgpu.h>
#include <rapidjson/document.h>

#include "Fury/Platform/PlatformWindow.h"
#include "Fury/RHI/WebGPU/WgpuCompat.h"
#if PLATFORM_MACOS
#include <CoreFoundation/CoreFoundation.h>
#include "Fury/RHI/Metal/MetalWindowBridge.h"
#endif

namespace fury
{
	namespace
	{
		constexpr uint32_t kSize = 64;
		constexpr uint32_t kBytesPerRow = 256;

		WGPUStringView View(const char* text)
		{
			return { text, WGPU_STRLEN };
		}

		bool Wait(WGPUInstance instance, WGPUFuture future)
		{
			WGPUFutureWaitInfo wait = WGPU_FUTURE_WAIT_INFO_INIT;
			wait.future = future;
			return wgpuInstanceWaitAny(instance, 1, &wait, UINT64_MAX) == WGPUWaitStatus_Success
				&& wait.completed == WGPU_TRUE;
		}

		struct DeviceState
		{
			std::vector<std::string> Errors;
			bool Lost = false;
		};

		void OnDeviceLost(const WGPUDevice*, WGPUDeviceLostReason, WGPUStringView message, void* userdata1, void*)
		{
			auto* state = static_cast<DeviceState*>(userdata1);
			state->Lost = true;
			state->Errors.push_back("device lost: " + webgpu::ToString(message));
		}

		void OnError(const WGPUDevice*, WGPUErrorType, WGPUStringView message, void* userdata1, void*)
		{
			auto* state = static_cast<DeviceState*>(userdata1);
			state->Errors.push_back(webgpu::ToString(message));
			std::cerr << "webgpu-spike: Dawn error: " << state->Errors.back() << "\n";
		}

		struct Context
		{
			WGPUInstance Instance = nullptr;
			WGPUAdapter Adapter = nullptr;
			WGPUDevice Device = nullptr;
			WGPUQueue Queue = nullptr;
			DeviceState State;

			~Context()
			{
				if (Queue != nullptr) wgpuQueueRelease(Queue);
				if (Device != nullptr) wgpuDeviceRelease(Device);
				if (Adapter != nullptr) wgpuAdapterRelease(Adapter);
				webgpu::ReleaseInstance(Instance);
			}
		};

		bool CreateDevice(Context& context, WGPUSurface compatibleSurface)
		{
			if (context.Instance == nullptr)
				context.Instance = webgpu::CreateInstance();
			if (context.Instance == nullptr)
			{
				std::cerr << "webgpu-spike: instance creation failed\n";
				return false;
			}

			WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
			options.featureLevel = WGPUFeatureLevel_Core;
			options.powerPreference = WGPUPowerPreference_HighPerformance;
			options.compatibleSurface = compatibleSurface;
			WGPURequestAdapterCallbackInfo callback = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
			callback.mode = WGPUCallbackMode_WaitAnyOnly;
			callback.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message,
				void* userdata1, void*)
			{
				auto* result = static_cast<Context*>(userdata1);
				if (status != WGPURequestAdapterStatus_Success)
					result->State.Errors.push_back("adapter request: " + webgpu::ToString(message));
				else
					result->Adapter = adapter;
			};
			callback.userdata1 = &context;
			if (!Wait(context.Instance, wgpuInstanceRequestAdapter(context.Instance, &options, callback))
				|| context.Adapter == nullptr)
			{
				std::cerr << "webgpu-spike: adapter request failed\n";
				return false;
			}

			WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
			if (wgpuAdapterGetInfo(context.Adapter, &info) == WGPUStatus_Success)
			{
				std::cout << "webgpu-spike: adapter=" << webgpu::ToString(info.device)
					<< " backend=" << static_cast<unsigned int>(info.backendType) << "\n";
				wgpuAdapterInfoFreeMembers(info);
			}

			WGPUDeviceDescriptor desc = WGPU_DEVICE_DESCRIPTOR_INIT;
			desc.label = View("Fury WebGPU spike");
			desc.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
			desc.deviceLostCallbackInfo.callback = OnDeviceLost;
			desc.deviceLostCallbackInfo.userdata1 = &context.State;
			desc.uncapturedErrorCallbackInfo.callback = OnError;
			desc.uncapturedErrorCallbackInfo.userdata1 = &context.State;
			WGPURequestDeviceCallbackInfo deviceCallback = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
			deviceCallback.mode = WGPUCallbackMode_WaitAnyOnly;
			deviceCallback.callback = [](WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message,
				void* userdata1, void*)
			{
				auto* result = static_cast<Context*>(userdata1);
				if (status != WGPURequestDeviceStatus_Success)
					result->State.Errors.push_back("device request: " + webgpu::ToString(message));
				else
					result->Device = device;
			};
			deviceCallback.userdata1 = &context;
			if (!Wait(context.Instance, wgpuAdapterRequestDevice(context.Adapter, &desc, deviceCallback))
				|| context.Device == nullptr)
			{
				std::cerr << "webgpu-spike: device request failed\n";
				return false;
			}
			context.Queue = wgpuDeviceGetQueue(context.Device);
			return context.Queue != nullptr;
		}

		WGPUShaderModule CreateShader(WGPUDevice device)
		{
			static const char kShader[] = R"(
				@vertex fn vs(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
					var positions = array<vec2f, 3>(
						vec2f(-0.8, -0.8), vec2f(0.8, -0.8), vec2f(0.0, 0.8));
					return vec4f(positions[index], 0.0, 1.0);
				}
				@fragment fn fs() -> @location(0) vec4f {
					return vec4f(0.0, 1.0, 0.0, 1.0);
				}
			)";
			WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
			source.code = { kShader, sizeof(kShader) - 1 };
			WGPUShaderModuleDescriptor desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
			desc.nextInChain = &source.chain;
			desc.label = View("WebGPU triangle");
			return wgpuDeviceCreateShaderModule(device, &desc);
		}

		WGPURenderPipeline CreatePipeline(WGPUDevice device, WGPUShaderModule shader, WGPUTextureFormat format)
		{
			WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
			target.format = format;
			WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
			fragment.module = shader;
			fragment.entryPoint = View("fs");
			fragment.targetCount = 1;
			fragment.targets = &target;
			WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
			desc.label = View("WebGPU triangle pipeline");
			desc.vertex.module = shader;
			desc.vertex.entryPoint = View("vs");
			desc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
			desc.primitive.frontFace = WGPUFrontFace_CCW;
			desc.primitive.cullMode = WGPUCullMode_None;
			desc.fragment = &fragment;
			return wgpuDeviceCreateRenderPipeline(device, &desc);
		}

		void EncodeTriangle(WGPUDevice device, WGPURenderPipeline pipeline, WGPUTextureView target,
			WGPUTexture copySource = nullptr, WGPUBuffer readback = nullptr)
		{
			WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
			encoderDesc.label = View("WebGPU triangle encoder");
			WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device, &encoderDesc);
			WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
			color.view = target;
			color.loadOp = WGPULoadOp_Clear;
			color.storeOp = WGPUStoreOp_Store;
			color.clearValue = { 0.0, 0.0, 0.0, 1.0 };
			WGPURenderPassDescriptor passDesc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
			passDesc.label = View("WebGPU triangle pass");
			passDesc.colorAttachmentCount = 1;
			passDesc.colorAttachments = &color;
			WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &passDesc);
			wgpuRenderPassEncoderSetPipeline(pass, pipeline);
			wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
			wgpuRenderPassEncoderEnd(pass);
			wgpuRenderPassEncoderRelease(pass);
			if (readback != nullptr)
			{
				WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
				source.texture = copySource;
				WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
				destination.buffer = readback;
				destination.layout.bytesPerRow = kBytesPerRow;
				destination.layout.rowsPerImage = kSize;
				WGPUExtent3D size = { kSize, kSize, 1 };
				wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &destination, &size);
			}
			WGPUCommandBufferDescriptor commandDesc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
			WGPUCommandBuffer command = wgpuCommandEncoderFinish(encoder, &commandDesc);
			WGPUQueue queue = wgpuDeviceGetQueue(device);
			wgpuQueueSubmit(queue, 1, &command);
			wgpuCommandBufferRelease(command);
			wgpuCommandEncoderRelease(encoder);
			wgpuQueueRelease(queue);
		}

		bool WaitForQueue(Context& context)
		{
			WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
			callback.mode = WGPUCallbackMode_WaitAnyOnly;
			WGPUQueueWorkDoneStatus status = WGPUQueueWorkDoneStatus_Error;
			callback.callback = [](WGPUQueueWorkDoneStatus value, WGPUStringView, void* userdata1, void*)
			{
				*static_cast<WGPUQueueWorkDoneStatus*>(userdata1) = value;
			};
			callback.userdata1 = &status;
			return Wait(context.Instance, wgpuQueueOnSubmittedWorkDone(context.Queue, callback))
				&& status == WGPUQueueWorkDoneStatus_Success;
		}

		bool ProbeOffscreen(Context& context, WGPUShaderModule shader)
		{
			WGPUTextureDescriptor textureDesc = WGPU_TEXTURE_DESCRIPTOR_INIT;
			textureDesc.label = View("WebGPU offscreen target");
			textureDesc.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
			textureDesc.dimension = WGPUTextureDimension_2D;
			textureDesc.size = { kSize, kSize, 1 };
			textureDesc.format = WGPUTextureFormat_RGBA8Unorm;
			WGPUTexture texture = wgpuDeviceCreateTexture(context.Device, &textureDesc);
			WGPUTextureView view = wgpuTextureCreateView(texture, nullptr);
			WGPURenderPipeline pipeline = CreatePipeline(context.Device, shader, textureDesc.format);
			WGPUBufferDescriptor bufferDesc = WGPU_BUFFER_DESCRIPTOR_INIT;
			bufferDesc.label = View("WebGPU readback");
			bufferDesc.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
			bufferDesc.size = kBytesPerRow * kSize;
			WGPUBuffer readback = wgpuDeviceCreateBuffer(context.Device, &bufferDesc);
			if (texture == nullptr || view == nullptr || pipeline == nullptr || readback == nullptr)
			{
				std::cerr << "webgpu-spike: offscreen resource creation failed\n";
				return false;
			}
			EncodeTriangle(context.Device, pipeline, view, texture, readback);

			WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
			callback.mode = WGPUCallbackMode_WaitAnyOnly;
			WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Error;
			callback.callback = [](WGPUMapAsyncStatus value, WGPUStringView, void* userdata1, void*)
			{
				*static_cast<WGPUMapAsyncStatus*>(userdata1) = value;
			};
			callback.userdata1 = &status;
			if (!Wait(context.Instance, wgpuBufferMapAsync(readback, WGPUMapMode_Read, 0, bufferDesc.size, callback))
				|| status != WGPUMapAsyncStatus_Success)
			{
				std::cerr << "webgpu-spike: readback mapping failed\n";
				return false;
			}
			const auto* pixels = static_cast<const uint8_t*>(wgpuBufferGetConstMappedRange(readback, 0, bufferDesc.size));
			const uint8_t* center = pixels != nullptr
				? pixels + (kSize / 2 * kBytesPerRow + kSize / 2 * 4) : nullptr;
			const bool valid = center != nullptr && center[0] == 0 && center[1] == 255 && center[2] == 0 && center[3] == 255;
			if (pixels != nullptr)
				std::cout << "webgpu-spike: center_rgba=" << static_cast<unsigned int>(center[0]) << ","
					<< static_cast<unsigned int>(center[1]) << "," << static_cast<unsigned int>(center[2]) << ","
					<< static_cast<unsigned int>(center[3]) << "\n";
			wgpuBufferUnmap(readback);
			wgpuBufferRelease(readback);
			wgpuRenderPipelineRelease(pipeline);
			wgpuTextureViewRelease(view);
			wgpuTextureRelease(texture);
			return valid;
		}

		WGPUSurface CreateSurface(WGPUInstance instance, const NativeWindowDesc& native)
		{
			WGPUSurfaceDescriptor desc = WGPU_SURFACE_DESCRIPTOR_INIT;
			desc.label = View("Fury native WebGPU surface");
#if PLATFORM_MACOS
			WGPUSurfaceSourceMetalLayer source = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
			source.layer = native.Layer;
			desc.nextInChain = &source.chain;
#elif PLATFORM_WINDOWS
			WGPUSurfaceSourceWindowsHWND source = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
			source.hwnd = reinterpret_cast<void*>(native.Window);
			source.hinstance = native.Instance;
			desc.nextInChain = &source.chain;
#else
			(void)native;
			return nullptr;
#endif
			return wgpuInstanceCreateSurface(instance, &desc);
		}

		bool ProbeSurface(Context& context, WGPUShaderModule shader, WGPUSurface surface, WindowSize size)
		{
			WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
			if (wgpuSurfaceGetCapabilities(surface, context.Adapter, &capabilities) != WGPUStatus_Success
				|| capabilities.formatCount == 0)
			{
				std::cerr << "webgpu-spike: surface capabilities failed\n";
				return false;
			}
			WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
			config.device = context.Device;
			config.format = capabilities.formats[0];
			config.usage = WGPUTextureUsage_RenderAttachment;
			config.width = size.Width;
			config.height = size.Height;
			config.alphaMode = capabilities.alphaModes[0];
			config.presentMode = WGPUPresentMode_Fifo;
			wgpuSurfaceConfigure(surface, &config);
			wgpuSurfaceCapabilitiesFreeMembers(capabilities);

			WGPURenderPipeline pipeline = CreatePipeline(context.Device, shader, config.format);
			WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
			wgpuSurfaceGetCurrentTexture(surface, &current);
			if (current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal
				&& current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)
			{
				std::cerr << "webgpu-spike: surface acquisition failed status=" << current.status << "\n";
				return false;
			}
			WGPUTextureView view = wgpuTextureCreateView(current.texture, nullptr);
			EncodeTriangle(context.Device, pipeline, view);
			const WGPUStatus presentStatus = wgpuSurfacePresent(surface);
			const bool completed = WaitForQueue(context);
			std::cout << "webgpu-spike: surface_format=" << config.format << " present_status=" << presentStatus << "\n";
			wgpuTextureViewRelease(view);
			wgpuTextureRelease(current.texture);
			wgpuRenderPipelineRelease(pipeline);
			wgpuSurfaceUnconfigure(surface);
			return presentStatus == WGPUStatus_Success && completed;
		}
		std::string ReadText(const std::string& path)
		{
			std::ifstream stream(path, std::ios::binary);
			return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
		}

		WGPUShaderModule CreateShaderText(WGPUDevice device, const std::string& text, const char* label)
		{
			WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
			source.code = { text.data(), text.size() };
			WGPUShaderModuleDescriptor desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
			desc.nextInChain = &source.chain;
			desc.label = View(label);
			return wgpuDeviceCreateShaderModule(device, &desc);
		}

		WGPUBuffer CreateBuffer(WGPUDevice device, uint64_t size, WGPUBufferUsage usage, const char* label)
		{
			WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
			desc.label = View(label);
			desc.usage = usage;
			desc.size = size;
			return wgpuDeviceCreateBuffer(device, &desc);
		}

		struct BindingResources
		{
			WGPUShaderModule VertexShader = nullptr;
			WGPUShaderModule FragmentShader = nullptr;
			WGPUBindGroupLayout VertexLayout = nullptr;
			WGPUBindGroupLayout FragmentLayout = nullptr;
			WGPUPipelineLayout PipelineLayout = nullptr;
			WGPUBindGroup VertexGroup = nullptr;
			WGPUBindGroup FragmentGroup = nullptr;
			WGPURenderPipeline Pipeline = nullptr;
			WGPURenderPipeline SurfacePipeline = nullptr;
			WGPUBindGroupLayout ShadowLayout = nullptr;
			WGPUPipelineLayout ShadowPipelineLayout = nullptr;
			WGPUBindGroup ShadowGroup = nullptr;
			WGPURenderPipeline ShadowPipeline = nullptr;
			WGPUShaderModule ShadowShader = nullptr;
			WGPUTexture ShadowMap = nullptr;
			WGPUTextureView ShadowView = nullptr;
			WGPUSampler ShadowSampler = nullptr;
			WGPUBuffer Vertices = nullptr;
			WGPUBuffer VertexGlobals = nullptr;
			WGPUBuffer FragmentGlobals = nullptr;
			WGPUBuffer Readback = nullptr;
			WGPUTexture Source = nullptr;
			WGPUTexture Target = nullptr;
			WGPUTextureView SourceView = nullptr;
			WGPUTextureView TargetView = nullptr;
			WGPUSampler Sampler = nullptr;

			~BindingResources()
			{
				if (Sampler) wgpuSamplerRelease(Sampler);
				if (TargetView) wgpuTextureViewRelease(TargetView);
				if (SourceView) wgpuTextureViewRelease(SourceView);
				if (Target) wgpuTextureRelease(Target);
				if (Source) wgpuTextureRelease(Source);
				if (Readback) wgpuBufferRelease(Readback);
				if (FragmentGlobals) wgpuBufferRelease(FragmentGlobals);
				if (VertexGlobals) wgpuBufferRelease(VertexGlobals);
				if (Vertices) wgpuBufferRelease(Vertices);
				if (ShadowSampler) wgpuSamplerRelease(ShadowSampler);
				if (ShadowView) wgpuTextureViewRelease(ShadowView);
				if (ShadowMap) wgpuTextureRelease(ShadowMap);
				if (ShadowShader) wgpuShaderModuleRelease(ShadowShader);
				if (ShadowPipeline) wgpuRenderPipelineRelease(ShadowPipeline);
				if (ShadowGroup) wgpuBindGroupRelease(ShadowGroup);
				if (ShadowPipelineLayout) wgpuPipelineLayoutRelease(ShadowPipelineLayout);
				if (ShadowLayout) wgpuBindGroupLayoutRelease(ShadowLayout);
				if (SurfacePipeline) wgpuRenderPipelineRelease(SurfacePipeline);
				if (Pipeline) wgpuRenderPipelineRelease(Pipeline);
				if (FragmentGroup) wgpuBindGroupRelease(FragmentGroup);
				if (VertexGroup) wgpuBindGroupRelease(VertexGroup);
				if (PipelineLayout) wgpuPipelineLayoutRelease(PipelineLayout);
				if (FragmentLayout) wgpuBindGroupLayoutRelease(FragmentLayout);
				if (VertexLayout) wgpuBindGroupLayoutRelease(VertexLayout);
				if (FragmentShader) wgpuShaderModuleRelease(FragmentShader);
				if (VertexShader) wgpuShaderModuleRelease(VertexShader);
			}
		};

		void EncodeBindingDraws(Context& context, BindingResources& resources, WGPURenderPipeline pipeline,
			WGPUTexture target, WGPUTextureView targetView, WGPUBuffer readback, uint32_t stride)
		{
			WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
			WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(context.Device, &encoderDesc);
			WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
			color.view = targetView;
			color.loadOp = WGPULoadOp_Clear;
			color.storeOp = WGPUStoreOp_Store;
			WGPURenderPassDescriptor passDesc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
			passDesc.colorAttachmentCount = 1;
			passDesc.colorAttachments = &color;
			WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &passDesc);
			wgpuRenderPassEncoderSetPipeline(pass, pipeline);
			wgpuRenderPassEncoderSetVertexBuffer(pass, 0, resources.Vertices, 0, sizeof(float) * 12);
			wgpuRenderPassEncoderSetBindGroup(pass, 0, resources.VertexGroup, 0, nullptr);
			uint32_t dynamicOffset = 0;
			wgpuRenderPassEncoderSetBindGroup(pass, 1, resources.FragmentGroup, 1, &dynamicOffset);
			wgpuRenderPassEncoderSetScissorRect(pass, 0, 0, kSize / 2, kSize);
			wgpuRenderPassEncoderDraw(pass, 6, 1, 0, 0);
			dynamicOffset = stride;
			wgpuRenderPassEncoderSetBindGroup(pass, 1, resources.FragmentGroup, 1, &dynamicOffset);
			wgpuRenderPassEncoderSetScissorRect(pass, kSize / 2, 0, kSize / 2, kSize);
			wgpuRenderPassEncoderDraw(pass, 6, 1, 0, 0);
			wgpuRenderPassEncoderEnd(pass);
			wgpuRenderPassEncoderRelease(pass);
			WGPUTexelCopyTextureInfo copySource = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
			copySource.texture = target;
			WGPUTexelCopyBufferInfo copyDestination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
			copyDestination.buffer = readback;
			copyDestination.layout.bytesPerRow = kBytesPerRow;
			copyDestination.layout.rowsPerImage = kSize;
			const WGPUExtent3D copySize = { kSize, kSize, 1 };
			wgpuCommandEncoderCopyTextureToBuffer(encoder, &copySource, &copyDestination, &copySize);
			WGPUCommandBufferDescriptor commandDesc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
			WGPUCommandBuffer command = wgpuCommandEncoderFinish(encoder, &commandDesc);
			wgpuQueueSubmit(context.Queue, 1, &command);
			wgpuCommandBufferRelease(command);
			wgpuCommandEncoderRelease(encoder);
		}

		bool ReadbackBindingPixels(Context& context, WGPUBuffer buffer, std::vector<uint8_t>& pixels)
		{
			WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
			callback.mode = WGPUCallbackMode_WaitAnyOnly;
			WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Error;
			callback.callback = [](WGPUMapAsyncStatus value, WGPUStringView, void* userdata1, void*)
			{
				*static_cast<WGPUMapAsyncStatus*>(userdata1) = value;
			};
			callback.userdata1 = &status;
			const uint64_t size = kBytesPerRow * kSize;
			if (!Wait(context.Instance, wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, size, callback))
				|| status != WGPUMapAsyncStatus_Success)
				return false;
			const auto* mapped = static_cast<const uint8_t*>(wgpuBufferGetConstMappedRange(buffer, 0, size));
			if (mapped == nullptr)
				return false;
			pixels.assign(mapped, mapped + size);
			wgpuBufferUnmap(buffer);
			return true;
		}

		bool ProbeShadow(Context& context, BindingResources& resources)
		{
			static const char kShadowShader[] = R"(
				@group(1u) @binding(3u) var shadow_image : texture_depth_2d;
				@group(1u) @binding(4u) var shadow_sampler : sampler_comparison;
				fn lit_outside_shadow(coord : vec3f) -> f32 {
					if (coord.x < 0.0 || coord.x > 1.0 || coord.y < 0.0 || coord.y > 1.0
						|| coord.z < 0.0 || coord.z > 1.0) {
						return 1.0;
					}
					return textureSampleCompare(shadow_image, shadow_sampler, coord.xy, coord.z);
				}
				@fragment fn main() -> @location(0u) vec4f {
					let lit = lit_outside_shadow(vec3f(-0.25, 0.5, 1.0));
					return vec4f(lit, lit, lit, 1.0);
				}
			)";
			resources.ShadowShader = CreateShaderText(context.Device, kShadowShader, "Lit-outside shadow WGSL");
			WGPUBindGroupLayoutEntry entries[2] = {
				WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT };
			entries[0].binding = 3;
			entries[0].visibility = WGPUShaderStage_Fragment;
			entries[0].texture.sampleType = WGPUTextureSampleType_Depth;
			entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
			entries[1].binding = 4;
			entries[1].visibility = WGPUShaderStage_Fragment;
			entries[1].sampler.type = WGPUSamplerBindingType_Comparison;
			WGPUBindGroupLayoutDescriptor layoutDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
			layoutDesc.entryCount = 2;
			layoutDesc.entries = entries;
			resources.ShadowLayout = wgpuDeviceCreateBindGroupLayout(context.Device, &layoutDesc);
			WGPUBindGroupLayout layouts[] = { resources.VertexLayout, resources.ShadowLayout };
			WGPUPipelineLayoutDescriptor pipelineLayoutDesc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
			pipelineLayoutDesc.bindGroupLayoutCount = 2;
			pipelineLayoutDesc.bindGroupLayouts = layouts;
			resources.ShadowPipelineLayout = wgpuDeviceCreatePipelineLayout(context.Device, &pipelineLayoutDesc);

			WGPUTextureDescriptor depthDesc = WGPU_TEXTURE_DESCRIPTOR_INIT;
			depthDesc.dimension = WGPUTextureDimension_2D;
			depthDesc.format = WGPUTextureFormat_Depth32Float;
			depthDesc.size = { 1, 1, 1 };
			depthDesc.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
			resources.ShadowMap = wgpuDeviceCreateTexture(context.Device, &depthDesc);
			resources.ShadowView = wgpuTextureCreateView(resources.ShadowMap, nullptr);
			WGPUSamplerDescriptor samplerDesc = WGPU_SAMPLER_DESCRIPTOR_INIT;
			samplerDesc.addressModeU = WGPUAddressMode_ClampToEdge;
			samplerDesc.addressModeV = WGPUAddressMode_ClampToEdge;
			samplerDesc.addressModeW = WGPUAddressMode_ClampToEdge;
			samplerDesc.magFilter = WGPUFilterMode_Nearest;
			samplerDesc.minFilter = WGPUFilterMode_Nearest;
			samplerDesc.compare = WGPUCompareFunction_LessEqual;
			resources.ShadowSampler = wgpuDeviceCreateSampler(context.Device, &samplerDesc);
			WGPUBindGroupEntry bindings[2] = { WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT };
			bindings[0].binding = 3;
			bindings[0].textureView = resources.ShadowView;
			bindings[1].binding = 4;
			bindings[1].sampler = resources.ShadowSampler;
			WGPUBindGroupDescriptor groupDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
			groupDesc.layout = resources.ShadowLayout;
			groupDesc.entryCount = 2;
			groupDesc.entries = bindings;
			resources.ShadowGroup = wgpuDeviceCreateBindGroup(context.Device, &groupDesc);

			WGPUVertexAttribute attribute = {};
			attribute.format = WGPUVertexFormat_Float32x2;
			attribute.shaderLocation = 0;
			WGPUVertexBufferLayout vertexBuffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
			vertexBuffer.arrayStride = sizeof(float) * 2;
			vertexBuffer.stepMode = WGPUVertexStepMode_Vertex;
			vertexBuffer.attributeCount = 1;
			vertexBuffer.attributes = &attribute;
			WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
			target.format = WGPUTextureFormat_RGBA8Unorm;
			WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
			fragment.module = resources.ShadowShader;
			fragment.entryPoint = View("main");
			fragment.targetCount = 1;
			fragment.targets = &target;
			WGPURenderPipelineDescriptor pipelineDesc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
			pipelineDesc.layout = resources.ShadowPipelineLayout;
			pipelineDesc.vertex.module = resources.VertexShader;
			pipelineDesc.vertex.entryPoint = View("main");
			pipelineDesc.vertex.bufferCount = 1;
			pipelineDesc.vertex.buffers = &vertexBuffer;
			pipelineDesc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
			pipelineDesc.primitive.cullMode = WGPUCullMode_None;
			pipelineDesc.fragment = &fragment;
			resources.ShadowPipeline = wgpuDeviceCreateRenderPipeline(context.Device, &pipelineDesc);
			if (!resources.ShadowShader || !resources.ShadowLayout || !resources.ShadowPipelineLayout
				|| !resources.ShadowMap || !resources.ShadowView || !resources.ShadowSampler
				|| !resources.ShadowGroup || !resources.ShadowPipeline)
				return false;

			WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
			WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(context.Device, &encoderDesc);
			WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
			depth.view = resources.ShadowView;
			depth.depthLoadOp = WGPULoadOp_Clear;
			depth.depthStoreOp = WGPUStoreOp_Store;
			depth.depthClearValue = 0.0f;
			WGPURenderPassDescriptor depthPassDesc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
			depthPassDesc.depthStencilAttachment = &depth;
			WGPURenderPassEncoder depthPass = wgpuCommandEncoderBeginRenderPass(encoder, &depthPassDesc);
			wgpuRenderPassEncoderEnd(depthPass);
			wgpuRenderPassEncoderRelease(depthPass);

			WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
			color.view = resources.TargetView;
			color.loadOp = WGPULoadOp_Clear;
			color.storeOp = WGPUStoreOp_Store;
			WGPURenderPassDescriptor passDesc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
			passDesc.colorAttachmentCount = 1;
			passDesc.colorAttachments = &color;
			WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &passDesc);
			wgpuRenderPassEncoderSetPipeline(pass, resources.ShadowPipeline);
			wgpuRenderPassEncoderSetVertexBuffer(pass, 0, resources.Vertices, 0, sizeof(float) * 12);
			wgpuRenderPassEncoderSetBindGroup(pass, 0, resources.VertexGroup, 0, nullptr);
			wgpuRenderPassEncoderSetBindGroup(pass, 1, resources.ShadowGroup, 0, nullptr);
			wgpuRenderPassEncoderDraw(pass, 6, 1, 0, 0);
			wgpuRenderPassEncoderEnd(pass);
			wgpuRenderPassEncoderRelease(pass);
			WGPUTexelCopyTextureInfo copySource = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
			copySource.texture = resources.Target;
			WGPUTexelCopyBufferInfo copyDestination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
			copyDestination.buffer = resources.Readback;
			copyDestination.layout.bytesPerRow = kBytesPerRow;
			copyDestination.layout.rowsPerImage = kSize;
			const WGPUExtent3D copySize = { kSize, kSize, 1 };
			wgpuCommandEncoderCopyTextureToBuffer(encoder, &copySource, &copyDestination, &copySize);
			WGPUCommandBufferDescriptor commandDesc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
			WGPUCommandBuffer command = wgpuCommandEncoderFinish(encoder, &commandDesc);
			wgpuQueueSubmit(context.Queue, 1, &command);
			wgpuCommandBufferRelease(command);
			wgpuCommandEncoderRelease(encoder);

			std::vector<uint8_t> pixels;
			if (!ReadbackBindingPixels(context, resources.Readback, pixels))
				return false;
			const uint8_t* center = pixels.data() + 32 * kBytesPerRow + 32 * 4;
			const bool lit = center[0] == 255 && center[1] == 255 && center[2] == 255 && center[3] == 255;
			std::cout << "webgpu-binding-spike: outside_shadow_rgba="
				<< static_cast<unsigned int>(center[0]) << "," << static_cast<unsigned int>(center[1]) << ","
				<< static_cast<unsigned int>(center[2]) << "," << static_cast<unsigned int>(center[3]) << "\n";
			return lit;
		}

		bool ProbeBindings(Context& context, const std::string& directory, WGPUSurface surface)
		{
			const std::string vertexText = ReadText(directory + "/binding.vert.wgsl");
			const std::string fragmentText = ReadText(directory + "/binding.frag.wgsl");
			const std::string reflectionText = ReadText(directory + "/binding.refl.json");
			rapidjson::Document reflection;
			reflection.Parse(reflectionText.c_str());
			if (vertexText.empty() || fragmentText.empty() || reflection.HasParseError()
				|| !reflection.IsObject() || reflection["schema"].GetUint() != 1)
			{
				std::cerr << "webgpu-binding-spike: invalid WGSL/reflection input\n";
				return false;
			}
			const auto& vertex = reflection["vertex"];
			const auto& fragment = reflection["fragment"];
			const auto& vertexGlobals = vertex["globals"];
			const auto& fragmentGlobals = fragment["globals"];
			const auto& texture = fragment["resources"]["source_texture_image"];
			const auto& sampler = fragment["resources"]["source_texture_sampler"];
			if (vertexGlobals["group"].GetUint() != 0 || fragmentGlobals["group"].GetUint() != 1
				|| texture["group"].GetUint() != 1 || sampler["group"].GetUint() != 1
				|| texture["binding"].GetUint() == sampler["binding"].GetUint())
			{
				std::cerr << "webgpu-binding-spike: binding collision or wrong stage group\n";
				return false;
			}

			BindingResources resources;
			resources.VertexShader = CreateShaderText(context.Device, vertexText, "Binding vertex WGSL");
			resources.FragmentShader = CreateShaderText(context.Device, fragmentText, "Binding fragment WGSL");

			WGPUBindGroupLayoutEntry vertexEntry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
			vertexEntry.binding = vertexGlobals["binding"].GetUint();
			vertexEntry.visibility = WGPUShaderStage_Vertex;
			vertexEntry.buffer.type = WGPUBufferBindingType_Uniform;
			vertexEntry.buffer.minBindingSize = vertexGlobals["size"].GetUint64();
			WGPUBindGroupLayoutDescriptor vertexLayoutDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
			vertexLayoutDesc.entryCount = 1;
			vertexLayoutDesc.entries = &vertexEntry;
			resources.VertexLayout = wgpuDeviceCreateBindGroupLayout(context.Device, &vertexLayoutDesc);

			WGPUBindGroupLayoutEntry fragmentEntries[3] = {
				WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT };
			fragmentEntries[0].binding = fragmentGlobals["binding"].GetUint();
			fragmentEntries[0].visibility = WGPUShaderStage_Fragment;
			fragmentEntries[0].buffer.type = WGPUBufferBindingType_Uniform;
			fragmentEntries[0].buffer.hasDynamicOffset = WGPU_TRUE;
			fragmentEntries[0].buffer.minBindingSize = fragmentGlobals["size"].GetUint64();
			fragmentEntries[1].binding = texture["binding"].GetUint();
			fragmentEntries[1].visibility = WGPUShaderStage_Fragment;
			fragmentEntries[1].texture.sampleType = WGPUTextureSampleType_Float;
			fragmentEntries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
			fragmentEntries[2].binding = sampler["binding"].GetUint();
			fragmentEntries[2].visibility = WGPUShaderStage_Fragment;
			fragmentEntries[2].sampler.type = WGPUSamplerBindingType_Filtering;
			WGPUBindGroupLayoutDescriptor fragmentLayoutDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
			fragmentLayoutDesc.entryCount = 3;
			fragmentLayoutDesc.entries = fragmentEntries;
			resources.FragmentLayout = wgpuDeviceCreateBindGroupLayout(context.Device, &fragmentLayoutDesc);

			WGPUBindGroupLayout layouts[] = { resources.VertexLayout, resources.FragmentLayout };
			WGPUPipelineLayoutDescriptor pipelineLayoutDesc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
			pipelineLayoutDesc.bindGroupLayoutCount = 2;
			pipelineLayoutDesc.bindGroupLayouts = layouts;
			resources.PipelineLayout = wgpuDeviceCreatePipelineLayout(context.Device, &pipelineLayoutDesc);

			WGPULimits limits = WGPU_LIMITS_INIT;
			if (wgpuDeviceGetLimits(context.Device, &limits) != WGPUStatus_Success
				|| limits.minUniformBufferOffsetAlignment < 16)
				return false;
			const uint64_t stride = limits.minUniformBufferOffsetAlignment;
			resources.VertexGlobals = CreateBuffer(context.Device, vertexGlobals["size"].GetUint64(),
				WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, "Vertex globals");
			resources.FragmentGlobals = CreateBuffer(context.Device, stride * 2,
				WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, "Fragment uniform ring");
			const auto& scale = vertexGlobals["members"]["position_scale"]["default"];
			const float scaleValues[] = { scale[0].GetFloat(), scale[1].GetFloat() };
			const float red[] = { 1.0f, 0.0f, 0.0f, 1.0f };
			const float blue[] = { 0.0f, 0.0f, 1.0f, 1.0f };
			wgpuQueueWriteBuffer(context.Queue, resources.VertexGlobals, 0, scaleValues, sizeof(scaleValues));
			wgpuQueueWriteBuffer(context.Queue, resources.FragmentGlobals, 0, red, sizeof(red));
			wgpuQueueWriteBuffer(context.Queue, resources.FragmentGlobals, stride, blue, sizeof(blue));

			const float positions[] = {
				-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f,
				-1.0f, 1.0f, 1.0f, -1.0f, 1.0f, 1.0f };
			resources.Vertices = CreateBuffer(context.Device, sizeof(positions),
				WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst, "Binding quad");
			wgpuQueueWriteBuffer(context.Queue, resources.Vertices, 0, positions, sizeof(positions));

			WGPUTextureDescriptor textureDesc = WGPU_TEXTURE_DESCRIPTOR_INIT;
			textureDesc.dimension = WGPUTextureDimension_2D;
			textureDesc.format = WGPUTextureFormat_RGBA8Unorm;
			textureDesc.size = { 2, 2, 1 };
			textureDesc.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
			resources.Source = wgpuDeviceCreateTexture(context.Device, &textureDesc);
			resources.SourceView = wgpuTextureCreateView(resources.Source, nullptr);
			const uint8_t white[16] = {
				255, 255, 255, 255, 255, 255, 255, 255,
				128, 128, 128, 255, 128, 128, 128, 255 };
			WGPUTexelCopyTextureInfo uploadTarget = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
			uploadTarget.texture = resources.Source;
			WGPUTexelCopyBufferLayout uploadLayout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
			uploadLayout.bytesPerRow = 8;
			uploadLayout.rowsPerImage = 2;
			const WGPUExtent3D uploadSize = { 2, 2, 1 };
			wgpuQueueWriteTexture(context.Queue, &uploadTarget, white, sizeof(white), &uploadLayout, &uploadSize);
			WGPUSamplerDescriptor samplerDesc = WGPU_SAMPLER_DESCRIPTOR_INIT;
			samplerDesc.addressModeU = WGPUAddressMode_ClampToEdge;
			samplerDesc.addressModeV = WGPUAddressMode_ClampToEdge;
			samplerDesc.addressModeW = WGPUAddressMode_ClampToEdge;
			samplerDesc.magFilter = WGPUFilterMode_Nearest;
			samplerDesc.minFilter = WGPUFilterMode_Nearest;
			samplerDesc.mipmapFilter = WGPUMipmapFilterMode_Nearest;
			resources.Sampler = wgpuDeviceCreateSampler(context.Device, &samplerDesc);

			WGPUBindGroupEntry vertexBinding = WGPU_BIND_GROUP_ENTRY_INIT;
			vertexBinding.binding = vertexGlobals["binding"].GetUint();
			vertexBinding.buffer = resources.VertexGlobals;
			vertexBinding.size = vertexGlobals["size"].GetUint64();
			WGPUBindGroupDescriptor vertexGroupDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
			vertexGroupDesc.layout = resources.VertexLayout;
			vertexGroupDesc.entryCount = 1;
			vertexGroupDesc.entries = &vertexBinding;
			resources.VertexGroup = wgpuDeviceCreateBindGroup(context.Device, &vertexGroupDesc);

			WGPUBindGroupEntry fragmentBindings[3] = {
				WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT };
			fragmentBindings[0].binding = fragmentGlobals["binding"].GetUint();
			fragmentBindings[0].buffer = resources.FragmentGlobals;
			fragmentBindings[0].size = fragmentGlobals["size"].GetUint64();
			fragmentBindings[1].binding = texture["binding"].GetUint();
			fragmentBindings[1].textureView = resources.SourceView;
			fragmentBindings[2].binding = sampler["binding"].GetUint();
			fragmentBindings[2].sampler = resources.Sampler;
			WGPUBindGroupDescriptor fragmentGroupDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
			fragmentGroupDesc.layout = resources.FragmentLayout;
			fragmentGroupDesc.entryCount = 3;
			fragmentGroupDesc.entries = fragmentBindings;
			resources.FragmentGroup = wgpuDeviceCreateBindGroup(context.Device, &fragmentGroupDesc);

			WGPUVertexAttribute attribute = {};
			attribute.format = WGPUVertexFormat_Float32x2;
			attribute.offset = 0;
			attribute.shaderLocation = 0;
			WGPUVertexBufferLayout vertexBuffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
			vertexBuffer.arrayStride = sizeof(float) * 2;
			vertexBuffer.stepMode = WGPUVertexStepMode_Vertex;
			vertexBuffer.attributeCount = 1;
			vertexBuffer.attributes = &attribute;
			WGPUColorTargetState colorTarget = WGPU_COLOR_TARGET_STATE_INIT;
			colorTarget.format = WGPUTextureFormat_RGBA8Unorm;
			WGPUFragmentState fragmentState = WGPU_FRAGMENT_STATE_INIT;
			fragmentState.module = resources.FragmentShader;
			fragmentState.entryPoint = View("main");
			fragmentState.targetCount = 1;
			fragmentState.targets = &colorTarget;
			WGPURenderPipelineDescriptor pipelineDesc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
			pipelineDesc.layout = resources.PipelineLayout;
			pipelineDesc.vertex.module = resources.VertexShader;
			const char* offscreenEntry = vertex["offscreen_entry"].GetString();
			pipelineDesc.vertex.entryPoint = { offscreenEntry, WGPU_STRLEN };
			pipelineDesc.vertex.bufferCount = 1;
			pipelineDesc.vertex.buffers = &vertexBuffer;
			pipelineDesc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
			pipelineDesc.primitive.cullMode = WGPUCullMode_None;
			pipelineDesc.fragment = &fragmentState;
			resources.Pipeline = wgpuDeviceCreateRenderPipeline(context.Device, &pipelineDesc);

			textureDesc.size = { kSize, kSize, 1 };
			textureDesc.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
			resources.Target = wgpuDeviceCreateTexture(context.Device, &textureDesc);
			resources.TargetView = wgpuTextureCreateView(resources.Target, nullptr);
			resources.Readback = CreateBuffer(context.Device, kBytesPerRow * kSize,
				WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, "Binding readback");
			if (!resources.VertexShader || !resources.FragmentShader || !resources.VertexLayout
				|| !resources.FragmentLayout || !resources.PipelineLayout || !resources.VertexGroup
				|| !resources.FragmentGroup || !resources.Pipeline || !resources.Vertices
				|| !resources.VertexGlobals || !resources.FragmentGlobals || !resources.Readback
				|| !resources.Source || !resources.Target || !resources.SourceView || !resources.TargetView
				|| !resources.Sampler)
			{
				std::cerr << "webgpu-binding-spike: resource creation failed\n";
				return false;
			}

			EncodeBindingDraws(context, resources, resources.Pipeline, resources.Target, resources.TargetView,
				resources.Readback, static_cast<uint32_t>(stride));
			std::vector<uint8_t> pixels;
			if (!ReadbackBindingPixels(context, resources.Readback, pixels))
				return false;
			auto pixel = [](const std::vector<uint8_t>& data, uint32_t x, uint32_t y)
			{
				return data.data() + y * kBytesPerRow + x * 4;
			};
			auto matches = [](const uint8_t* value, uint8_t r, uint8_t g, uint8_t b)
			{
				return value[0] == r && value[1] == g && value[2] == b && value[3] == 255;
			};
			const bool offscreenValid = matches(pixel(pixels, 16, 0), 255, 0, 0)
				&& matches(pixel(pixels, 48, 0), 0, 0, 255)
				&& matches(pixel(pixels, 16, 63), 128, 0, 0)
				&& matches(pixel(pixels, 48, 63), 0, 0, 128);
			std::ofstream raw(directory + "/binding.rgba", std::ios::binary);
			raw.write(reinterpret_cast<const char*>(pixels.data()), pixels.size());
			raw.close();
			std::cout << "webgpu-binding-spike: stride=" << stride
				<< " offscreen_top_r=" << static_cast<unsigned int>(pixel(pixels, 16, 0)[0])
				<< " offscreen_bottom_r=" << static_cast<unsigned int>(pixel(pixels, 16, 63)[0]) << "\n";

			WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
			if (surface == nullptr
				|| wgpuSurfaceGetCapabilities(surface, context.Adapter, &capabilities) != WGPUStatus_Success
				|| capabilities.formatCount == 0 || capabilities.alphaModeCount == 0
				|| (capabilities.usages & WGPUTextureUsage_CopySrc) == 0)
				return false;
			WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
			config.device = context.Device;
			config.format = capabilities.formats[0];
			config.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
			config.width = kSize;
			config.height = kSize;
			config.alphaMode = capabilities.alphaModes[0];
			config.presentMode = WGPUPresentMode_Fifo;
			wgpuSurfaceConfigure(surface, &config);
			wgpuSurfaceCapabilitiesFreeMembers(capabilities);

			colorTarget.format = config.format;
			pipelineDesc.vertex.entryPoint = View("main");
			resources.SurfacePipeline = wgpuDeviceCreateRenderPipeline(context.Device, &pipelineDesc);
			WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
			wgpuSurfaceGetCurrentTexture(surface, &current);
			if (resources.SurfacePipeline == nullptr
				|| (current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal
					&& current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal))
				return false;
			WGPUTextureView surfaceView = wgpuTextureCreateView(current.texture, nullptr);
			EncodeBindingDraws(context, resources, resources.SurfacePipeline, current.texture, surfaceView,
				resources.Readback, static_cast<uint32_t>(stride));
			const WGPUStatus presentStatus = wgpuSurfacePresent(surface);
			std::vector<uint8_t> surfacePixels;
			const bool surfaceRead = ReadbackBindingPixels(context, resources.Readback, surfacePixels);
			wgpuTextureViewRelease(surfaceView);
			wgpuTextureRelease(current.texture);
			wgpuSurfaceUnconfigure(surface);
			if (!surfaceRead || presentStatus != WGPUStatus_Success)
				return false;
			std::ofstream surfaceRaw(directory + "/binding_surface.rgba", std::ios::binary);
			surfaceRaw.write(reinterpret_cast<const char*>(surfacePixels.data()), surfacePixels.size());
			const uint32_t redChannel = config.format == WGPUTextureFormat_BGRA8Unorm ? 2 : 0;
			const uint32_t blueChannel = config.format == WGPUTextureFormat_BGRA8Unorm ? 0 : 2;
			auto surfaceMatches = [&](const uint8_t* value, uint8_t r, uint8_t g, uint8_t b)
			{
				return value[redChannel] == r && value[1] == g && value[blueChannel] == b && value[3] == 255;
			};
			const bool surfaceValid = surfaceMatches(pixel(surfacePixels, 16, 0), 128, 0, 0)
				&& surfaceMatches(pixel(surfacePixels, 48, 0), 0, 0, 128)
				&& surfaceMatches(pixel(surfacePixels, 16, 63), 255, 0, 0)
				&& surfaceMatches(pixel(surfacePixels, 48, 63), 0, 0, 255);
			std::cout << "webgpu-binding-spike: backbuffer_top_r="
				<< static_cast<unsigned int>(pixel(surfacePixels, 16, 0)[redChannel])
				<< " backbuffer_bottom_r=" << static_cast<unsigned int>(pixel(surfacePixels, 16, 63)[redChannel]) << "\n";
			const bool shadowValid = ProbeShadow(context, resources);
			return offscreenValid && surfaceValid && shadowValid;
		}
	}

	int RunWebGPUSpike(PlatformWindow& window)
	{
		NativeWindowDesc native = window.GetNativeWindowDesc();
#if PLATFORM_MACOS
		if (native.Layer == nullptr)
			native.Layer = MetalAttachLayer(native);
		if (native.Layer == nullptr)
		{
			std::cerr << "webgpu-spike: Metal layer creation failed\n";
			return 1;
		}
#endif
		Context context;
		context.Instance = webgpu::CreateInstance();
		WGPUSurface surface = context.Instance != nullptr ? CreateSurface(context.Instance, native) : nullptr;
		if (!CreateDevice(context, surface))
			return 1;
		WGPUShaderModule shader = CreateShader(context.Device);
		const bool offscreen = shader != nullptr && ProbeOffscreen(context, shader);
		const bool presented = shader != nullptr && surface != nullptr
			&& ProbeSurface(context, shader, surface, window.GetDrawableSize());
		if (shader != nullptr) wgpuShaderModuleRelease(shader);
		if (surface != nullptr) wgpuSurfaceRelease(surface);
#if PLATFORM_MACOS
		if (native.Layer != nullptr) CFRelease(native.Layer);
#endif
		const bool valid = offscreen && presented && !context.State.Lost && context.State.Errors.empty();
		std::cout << "webgpu-spike: dawn=" << webgpu::DawnRevision() << " offscreen=" << offscreen
			<< " surface=" << presented << " validation_errors=" << context.State.Errors.size()
			<< (valid ? " PASS\n" : " FAIL\n");
		return valid ? 0 : 1;
	}

	int RunWebGPUBindingSpike(PlatformWindow& window, const char* artifactDirectory)
	{
		if (artifactDirectory == nullptr || artifactDirectory[0] == '\0')
		{
			std::cerr << "webgpu-binding-spike: artifact directory is required\n";
			return 1;
		}
		NativeWindowDesc native = window.GetNativeWindowDesc();
#if PLATFORM_MACOS
		if (native.Layer == nullptr)
			native.Layer = MetalAttachLayer(native);
		if (native.Layer == nullptr)
			return 1;
#endif
		Context context;
		context.Instance = webgpu::CreateInstance();
		WGPUSurface surface = context.Instance != nullptr ? CreateSurface(context.Instance, native) : nullptr;
		if (!CreateDevice(context, surface))
			return 1;
		const bool rendered = ProbeBindings(context, artifactDirectory, surface);
		if (surface != nullptr) wgpuSurfaceRelease(surface);
#if PLATFORM_MACOS
		if (native.Layer != nullptr) CFRelease(native.Layer);
#endif
		const bool valid = rendered && !context.State.Lost && context.State.Errors.empty();
		std::cout << "webgpu-binding-spike: validation_errors=" << context.State.Errors.size()
			<< (valid ? " PASS\n" : " FAIL\n");
		return valid ? 0 : 1;
	}
}
