#include "Fury/RHI/WebGPU/WgpuCompat.h"

#include <cstring>
#include <sstream>

#include "Fury/RHI/Metal/MetalWindowBridge.h"
#if PLATFORM_MACOS
#include <CoreFoundation/CoreFoundation.h>
#elif PLATFORM_WINDOWS
#include <windows.h>
#endif

namespace fury::webgpu
{
	namespace
	{
		WGPUStringView View(const char* text)
		{
			return { text, WGPU_STRLEN };
		}

		void RecordError(WgpuContext& context, const std::string& message)
		{
			std::lock_guard<std::mutex> lock(context.ErrorMutex);
			context.Errors.push_back(message);
		}

		WGPUSurface CreateSurface(WGPUInstance instance, const NativeWindowDesc& native)
		{
			if (native.Type == NativeWindowType::None)
				return nullptr;
			WGPUSurfaceDescriptor desc = WGPU_SURFACE_DESCRIPTOR_INIT;
			desc.label = View("Fury WebGPU surface");
#if PLATFORM_MACOS
			if (native.Type != NativeWindowType::Cocoa || native.Layer == nullptr)
				return nullptr;
			WGPUSurfaceSourceMetalLayer source = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
			source.layer = native.Layer;
			desc.nextInChain = &source.chain;
#elif PLATFORM_WINDOWS
			if (native.Type != NativeWindowType::Win32 || native.Window == 0)
				return nullptr;
			WGPUSurfaceSourceWindowsHWND source = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
			source.hwnd = reinterpret_cast<void*>(native.Window);
			source.hinstance = native.Instance != nullptr ? native.Instance : GetModuleHandleA(nullptr);
			desc.nextInChain = &source.chain;
#else
			return nullptr;
#endif
			return wgpuInstanceCreateSurface(instance, &desc);
		}

		bool CheckLimits(const WGPULimits& available, const WGPULimits& required, std::string& error)
		{
			struct Check
			{
				uint64_t Available;
				uint64_t Required;
				const char* Name;
			};
			const Check checks[] = {
				{ available.maxTextureDimension2D, required.maxTextureDimension2D, "maxTextureDimension2D" },
				{ available.maxBindGroups, required.maxBindGroups, "maxBindGroups" },
				{ available.maxSampledTexturesPerShaderStage, required.maxSampledTexturesPerShaderStage, "maxSampledTexturesPerShaderStage" },
				{ available.maxSamplersPerShaderStage, required.maxSamplersPerShaderStage, "maxSamplersPerShaderStage" },
				{ available.maxUniformBuffersPerShaderStage, required.maxUniformBuffersPerShaderStage, "maxUniformBuffersPerShaderStage" },
				{ available.maxUniformBufferBindingSize, required.maxUniformBufferBindingSize, "maxUniformBufferBindingSize" },
				{ available.maxVertexBuffers, required.maxVertexBuffers, "maxVertexBuffers" },
				{ available.maxVertexAttributes, required.maxVertexAttributes, "maxVertexAttributes" },
				{ available.maxColorAttachments, required.maxColorAttachments, "maxColorAttachments" }
			};
			for (const auto& check : checks)
			{
				if (check.Available < check.Required)
				{
					error = std::string("WebGPU limit ") + check.Name + " is " + std::to_string(check.Available)
						+ ", required " + std::to_string(check.Required);
					return false;
				}
			}
			if (available.minUniformBufferOffsetAlignment > 256)
			{
				error = "WebGPU uniform offset alignment exceeds 256 bytes";
				return false;
			}
			return true;
		}
	}

	const char* DawnRevision()
	{
		return FURY_DAWN_REVISION;
	}

	WGPUInstance CreateInstance()
	{
		const WGPUInstanceFeatureName feature = WGPUInstanceFeatureName_TimedWaitAny;
		WGPUInstanceDescriptor desc = {};
		desc.requiredFeatureCount = 1;
		desc.requiredFeatures = &feature;
		return wgpuCreateInstance(&desc);
	}

	void ReleaseInstance(WGPUInstance instance)
	{
		if (instance != nullptr)
			wgpuInstanceRelease(instance);
	}

	std::string ToString(WGPUStringView value)
	{
		if (value.data == nullptr)
			return {};
		const size_t length = value.length == WGPU_STRLEN ? std::strlen(value.data) : value.length;
		return std::string(value.data, length);
	}

	bool Wait(WGPUInstance instance, WGPUFuture future)
	{
		WGPUFutureWaitInfo wait = WGPU_FUTURE_WAIT_INFO_INIT;
		wait.future = future;
		return wgpuInstanceWaitAny(instance, 1, &wait, UINT64_MAX) == WGPUWaitStatus_Success
			&& wait.completed == WGPU_TRUE;
	}

	bool CreateContext(const RHIWindowInfo& window, WgpuContext& context, std::string& error)
	{
		context.DrawableSize = window.DrawableSize;
		NativeWindowDesc native = window.NativeWindow;
#if PLATFORM_MACOS
		if (native.Type == NativeWindowType::Cocoa && native.Layer == nullptr)
		{
			context.OwnedLayer = MetalAttachLayer(native);
			native.Layer = context.OwnedLayer;
		}
#endif
		context.Instance = CreateInstance();
		if (context.Instance == nullptr)
		{
			error = "WebGPU instance creation failed";
			return false;
		}
		context.Surface = CreateSurface(context.Instance, native);

		WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
		options.featureLevel = WGPUFeatureLevel_Core;
		options.powerPreference = WGPUPowerPreference_HighPerformance;
		options.compatibleSurface = context.Surface;
		WGPURequestAdapterCallbackInfo callback = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_WaitAnyOnly;
		callback.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message,
			void* userdata1, void*)
		{
			auto* result = static_cast<WgpuContext*>(userdata1);
			if (status == WGPURequestAdapterStatus_Success)
				result->Adapter = adapter;
			else
				RecordError(*result, "adapter request: " + ToString(message));
		};
		callback.userdata1 = &context;
		if (!Wait(context.Instance, wgpuInstanceRequestAdapter(context.Instance, &options, callback))
			|| context.Adapter == nullptr)
		{
			error = "WebGPU adapter request failed";
			return false;
		}
		context.TextureCompressionBC = wgpuAdapterHasFeature(context.Adapter, WGPUFeatureName_TextureCompressionBC);
		context.Depth32FloatStencil8 = wgpuAdapterHasFeature(context.Adapter, WGPUFeatureName_Depth32FloatStencil8);

		WGPULimits required = WGPU_LIMITS_INIT;
		required.maxTextureDimension2D = 4096;
		required.maxBindGroups = 4;
		required.maxSampledTexturesPerShaderStage = 16;
		required.maxSamplersPerShaderStage = 16;
		required.maxUniformBuffersPerShaderStage = 12;
		required.maxUniformBufferBindingSize = 65536;
		required.maxVertexBuffers = 8;
		required.maxVertexAttributes = 16;
		required.maxColorAttachments = 4;
		WGPULimits adapterLimits = WGPU_LIMITS_INIT;
		if (wgpuAdapterGetLimits(context.Adapter, &adapterLimits) != WGPUStatus_Success
			|| !CheckLimits(adapterLimits, required, error))
		{
			if (error.empty()) error = "WebGPU adapter limits query failed";
			return false;
		}

		WGPUDeviceDescriptor desc = WGPU_DEVICE_DESCRIPTOR_INIT;
		desc.label = View("Fury WebGPU device");
		desc.requiredLimits = &required;
		WGPUFeatureName features[2];
		size_t featureCount = 0;
		if (context.TextureCompressionBC) features[featureCount++] = WGPUFeatureName_TextureCompressionBC;
		if (context.Depth32FloatStencil8) features[featureCount++] = WGPUFeatureName_Depth32FloatStencil8;
		desc.requiredFeatureCount = featureCount;
		desc.requiredFeatures = features;
		desc.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
		desc.deviceLostCallbackInfo.callback = [](const WGPUDevice*, WGPUDeviceLostReason,
			WGPUStringView message, void* userdata1, void*)
		{
			auto* result = static_cast<WgpuContext*>(userdata1);
			result->DeviceLost = true;
			RecordError(*result, "device lost: " + ToString(message));
		};
		desc.deviceLostCallbackInfo.userdata1 = &context;
		desc.uncapturedErrorCallbackInfo.callback = [](const WGPUDevice*, WGPUErrorType,
			WGPUStringView message, void* userdata1, void*)
		{
			RecordError(*static_cast<WgpuContext*>(userdata1), ToString(message));
		};
		desc.uncapturedErrorCallbackInfo.userdata1 = &context;
		WGPURequestDeviceCallbackInfo deviceCallback = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
		deviceCallback.mode = WGPUCallbackMode_WaitAnyOnly;
		deviceCallback.callback = [](WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message,
			void* userdata1, void*)
		{
			auto* result = static_cast<WgpuContext*>(userdata1);
			if (status == WGPURequestDeviceStatus_Success)
				result->Device = device;
			else
				RecordError(*result, "device request: " + ToString(message));
		};
		deviceCallback.userdata1 = &context;
		if (!Wait(context.Instance, wgpuAdapterRequestDevice(context.Adapter, &desc, deviceCallback))
			|| context.Device == nullptr)
		{
			error = "WebGPU device request failed";
			return false;
		}
		context.Queue = wgpuDeviceGetQueue(context.Device);
		if (context.Queue == nullptr || wgpuDeviceGetLimits(context.Device, &context.Limits) != WGPUStatus_Success)
		{
			error = "WebGPU queue or device limits creation failed";
			return false;
		}

		if (context.Surface != nullptr)
		{
			WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
			if (wgpuSurfaceGetCapabilities(context.Surface, context.Adapter, &capabilities) != WGPUStatus_Success)
			{
				error = "WebGPU surface capabilities query failed";
				return false;
			}
			for (size_t i = 0; i < capabilities.formatCount; ++i)
			{
				if (capabilities.formats[i] == WGPUTextureFormat_BGRA8Unorm
					|| capabilities.formats[i] == WGPUTextureFormat_RGBA8Unorm)
				{
					context.SurfaceFormat = capabilities.formats[i];
					break;
				}
			}
			context.SurfaceUsages = capabilities.usages;
			context.SurfaceAlphaMode = capabilities.alphaModeCount > 0
				? capabilities.alphaModes[0] : WGPUCompositeAlphaMode_Auto;
			wgpuSurfaceCapabilitiesFreeMembers(capabilities);
			if (context.SurfaceFormat == WGPUTextureFormat_Undefined)
			{
				error = "WebGPU surface has no non-sRGB RGBA/BGRA format";
				return false;
			}
		}
		return true;
	}

	void DeferRetirement(WgpuContext& context, uint64_t serial, std::function<void()> release)
	{
		if (serial <= context.CompletedSerial.load())
		{
			release();
			return;
		}
		std::lock_guard<std::mutex> lock(context.RetirementMutex);
		context.Retirements.emplace_back(serial, std::move(release));
	}

	void RetireDeletedResources(WgpuContext& context)
	{
		if (context.Instance != nullptr) wgpuInstanceProcessEvents(context.Instance);
		std::vector<std::function<void()>> releases;
		const uint64_t completed = context.CompletedSerial.load();
		{
			std::lock_guard<std::mutex> lock(context.RetirementMutex);
			auto it = context.Retirements.begin();
			while (it != context.Retirements.end())
			{
				if (it->first <= completed)
				{
					releases.push_back(std::move(it->second));
					it = context.Retirements.erase(it);
				}
				else
					++it;
			}
		}
		for (auto& release : releases) release();
	}

	void WaitForQueue(WgpuContext& context)
	{
		if (context.Queue == nullptr) return;
		WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_WaitAnyOnly;
		WGPUQueueWorkDoneStatus status = WGPUQueueWorkDoneStatus_Error;
		callback.callback = [](WGPUQueueWorkDoneStatus value, WGPUStringView, void* userdata1, void*)
		{
			*static_cast<WGPUQueueWorkDoneStatus*>(userdata1) = value;
		};
		callback.userdata1 = &status;
		Wait(context.Instance, wgpuQueueOnSubmittedWorkDone(context.Queue, callback));
		RetireDeletedResources(context);
	}

	namespace
	{
		void TrackSubmission(WgpuContext& context)
		{
			const uint64_t serial = ++context.SubmittedSerial;
			WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
			callback.mode = WGPUCallbackMode_AllowSpontaneous;
			callback.callback = [](WGPUQueueWorkDoneStatus status, WGPUStringView, void* userdata1, void* userdata2)
			{
				if (status != WGPUQueueWorkDoneStatus_Success) return;
				auto* target = static_cast<WgpuContext*>(userdata1);
				const uint64_t value = reinterpret_cast<uintptr_t>(userdata2);
				const uint64_t previous = target->CompletedSerial.load();
				if (value > previous) target->CompletedSerial.store(value);
			};
			callback.userdata1 = &context;
			callback.userdata2 = reinterpret_cast<void*>(serial);
			wgpuQueueOnSubmittedWorkDone(context.Queue, callback);
		}

		void ReleaseBackbuffer(WgpuContext& context)
		{
			if (context.BackbufferView != nullptr) wgpuTextureViewRelease(context.BackbufferView);
			if (context.Backbuffer != nullptr) wgpuTextureRelease(context.Backbuffer);
			context.BackbufferView = nullptr;
			context.Backbuffer = nullptr;
		}

		void ReleaseLastPresented(WgpuContext& context)
		{
			if (context.LastPresented != nullptr) wgpuTextureRelease(context.LastPresented);
			context.LastPresented = nullptr;
			context.LastPresentedWidth = context.LastPresentedHeight = 0;
		}

		bool ConfigureSurface(WgpuContext& context)
		{
			if (context.Surface == nullptr || context.DrawableSize.Width == 0 || context.DrawableSize.Height == 0)
				return false;
			if (context.SurfaceConfigured && context.ConfiguredWidth == context.DrawableSize.Width
				&& context.ConfiguredHeight == context.DrawableSize.Height)
				return true;
			WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
			config.device = context.Device;
			config.format = context.SurfaceFormat;
			config.usage = WGPUTextureUsage_RenderAttachment;
			if ((context.SurfaceUsages & WGPUTextureUsage_CopySrc) != 0)
				config.usage |= WGPUTextureUsage_CopySrc;
			config.width = context.DrawableSize.Width;
			config.height = context.DrawableSize.Height;
			config.alphaMode = context.SurfaceAlphaMode;
			config.presentMode = WGPUPresentMode_Fifo;
			wgpuSurfaceConfigure(context.Surface, &config);
			context.ConfiguredWidth = config.width;
			context.ConfiguredHeight = config.height;
			context.SurfaceConfigured = true;
			return true;
		}
	}

	bool BeginFrame(WgpuContext& context)
	{
		if (context.FrameActive || context.DeviceLost)
			return false;
		RetireDeletedResources(context);
		if (!ConfigureSurface(context))
			return false;
		for (int attempt = 0; attempt < 2 && context.Backbuffer == nullptr; ++attempt)
		{
			WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
			wgpuSurfaceGetCurrentTexture(context.Surface, &current);
			if (current.status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal
				|| current.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)
			{
				context.Backbuffer = current.texture;
				context.BackbufferView = wgpuTextureCreateView(current.texture, nullptr);
				break;
			}
			if (current.texture != nullptr) wgpuTextureRelease(current.texture);
			context.SurfaceConfigured = false;
			if (current.status != WGPUSurfaceGetCurrentTextureStatus_Outdated
				&& current.status != WGPUSurfaceGetCurrentTextureStatus_Lost)
				break;
		}
		if (context.BackbufferView == nullptr)
			return false;
		WGPUCommandEncoderDescriptor desc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
		desc.label = View("Fury frame encoder");
		context.FrameEncoder = wgpuDeviceCreateCommandEncoder(context.Device, &desc);
		context.FrameActive = context.FrameEncoder != nullptr;
		return context.FrameActive;
	}

	bool SubmitCommands(WgpuContext& context, WGPUCommandEncoder encoder)
	{
		WGPUCommandBufferDescriptor desc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
		WGPUCommandBuffer command = wgpuCommandEncoderFinish(encoder, &desc);
		if (command == nullptr) return false;
		wgpuQueueSubmit(context.Queue, 1, &command);
		wgpuCommandBufferRelease(command);
		TrackSubmission(context);
		return true;
	}

	bool EndFrame(WgpuContext& context)
	{
		if (!context.FrameActive || context.FrameEncoder == nullptr)
			return false;
		WGPUCommandBufferDescriptor desc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
		WGPUCommandBuffer command = wgpuCommandEncoderFinish(context.FrameEncoder, &desc);
		wgpuCommandEncoderRelease(context.FrameEncoder);
		context.FrameEncoder = nullptr;
		context.FrameActive = false;
		if (command == nullptr)
			return false;
		wgpuQueueSubmit(context.Queue, 1, &command);
		wgpuCommandBufferRelease(command);
		TrackSubmission(context);
		return true;
	}

	bool Present(WgpuContext& context)
	{
		if (context.Backbuffer == nullptr || context.FrameActive)
			return false;
		if (context.LastPresented != nullptr && (context.LastPresentedWidth != context.ConfiguredWidth
			|| context.LastPresentedHeight != context.ConfiguredHeight))
			ReleaseLastPresented(context);
		if (context.LastPresented == nullptr)
		{
			WGPUTextureDescriptor snapshotDesc = WGPU_TEXTURE_DESCRIPTOR_INIT;
			snapshotDesc.label = View("WebGPU presented readback");
			snapshotDesc.size = { context.ConfiguredWidth, context.ConfiguredHeight, 1 };
			snapshotDesc.format = context.SurfaceFormat;
			snapshotDesc.usage = WGPUTextureUsage_CopyDst | WGPUTextureUsage_CopySrc;
			context.LastPresented = wgpuDeviceCreateTexture(context.Device, &snapshotDesc);
			context.LastPresentedWidth = context.ConfiguredWidth;
			context.LastPresentedHeight = context.ConfiguredHeight;
		}
		if (context.LastPresented == nullptr) return false;
		WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
		WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(context.Device, &encoderDesc);
		if (encoder == nullptr) return false;
		WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
		source.texture = context.Backbuffer;
		WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
		destination.texture = context.LastPresented;
		const WGPUExtent3D extent = { context.ConfiguredWidth, context.ConfiguredHeight, 1 };
		wgpuCommandEncoderCopyTextureToTexture(encoder, &source, &destination, &extent);
		const bool copied = context.LastPresented != nullptr && encoder != nullptr && SubmitCommands(context, encoder);
		if (encoder != nullptr) wgpuCommandEncoderRelease(encoder);
		if (!copied) return false;
		const WGPUStatus status = wgpuSurfacePresent(context.Surface);
		ReleaseBackbuffer(context);
		return status == WGPUStatus_Success && !context.DeviceLost;
	}

	void DestroyContext(WgpuContext& context)
	{
		if (context.FrameActive) EndFrame(context);
		WaitForQueue(context);
		ReleaseBackbuffer(context);
		ReleaseLastPresented(context);
		if (context.Surface != nullptr && context.SurfaceConfigured)
			wgpuSurfaceUnconfigure(context.Surface);
		context.SurfaceConfigured = false;
		RetireDeletedResources(context);
		if (context.Surface != nullptr) wgpuSurfaceRelease(context.Surface);
		if (context.Queue != nullptr) wgpuQueueRelease(context.Queue);
		if (context.Device != nullptr) wgpuDeviceRelease(context.Device);
		if (context.Adapter != nullptr) wgpuAdapterRelease(context.Adapter);
		ReleaseInstance(context.Instance);
		context.Surface = nullptr;
		context.Queue = nullptr;
		context.Device = nullptr;
		context.Adapter = nullptr;
		context.Instance = nullptr;
#if PLATFORM_MACOS
		if (context.OwnedLayer != nullptr) CFRelease(context.OwnedLayer);
#endif
		context.OwnedLayer = nullptr;
	}

	bool HasErrors(const WgpuContext& context)
	{
		std::lock_guard<std::mutex> lock(context.ErrorMutex);
		return context.DeviceLost || !context.Errors.empty();
	}

	std::string ErrorText(const WgpuContext& context)
	{
		std::lock_guard<std::mutex> lock(context.ErrorMutex);
		std::ostringstream out;
		for (const auto& message : context.Errors)
			out << (out.tellp() > 0 ? " | " : "") << message;
		return out.str();
	}
}
