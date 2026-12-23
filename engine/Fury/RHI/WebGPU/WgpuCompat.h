#ifndef _FURY_RHI_WEBGPU_WGPU_COMPAT_H_
#define _FURY_RHI_WEBGPU_WGPU_COMPAT_H_

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <webgpu/webgpu.h>

#include "Fury/RHI/RHIDevice.h"

namespace fury::webgpu
{
	struct WgpuReadbackMailbox;

	struct WgpuContext
	{
		WGPUInstance Instance = nullptr;
		WGPUAdapter Adapter = nullptr;
		WGPUDevice Device = nullptr;
		WGPUQueue Queue = nullptr;
		WGPUSurface Surface = nullptr;
		WGPUCommandEncoder FrameEncoder = nullptr;
		WGPUTexture Backbuffer = nullptr;
		WGPUTextureView BackbufferView = nullptr;
		WGPUTexture LastPresented = nullptr;
		WGPUTextureView LastPresentedView = nullptr;
		WGPURenderPipeline PresentPipeline = nullptr;
		WGPUSampler PresentSampler = nullptr;
		WGPUBindGroupLayout PresentBindLayout = nullptr;
		bool OffscreenPresent = false;
		uint32_t LastPresentedWidth = 0;
		uint32_t LastPresentedHeight = 0;
		WGPULimits Limits = WGPU_LIMITS_INIT;
		WGPUTextureFormat SurfaceFormat = WGPUTextureFormat_Undefined;
		WGPUTextureUsage SurfaceUsages = WGPUTextureUsage_None;
		WGPUCompositeAlphaMode SurfaceAlphaMode = WGPUCompositeAlphaMode_Auto;
		bool TextureCompressionBC = false;
		bool Depth32FloatStencil8 = false;
		WindowSize DrawableSize;
		void* OwnedLayer = nullptr;
		bool DeviceLost = false;
		bool SurfaceConfigured = false;
		bool FrameActive = false;
		uint32_t ConfiguredWidth = 0;
		uint32_t ConfiguredHeight = 0;
		uint64_t SubmittedSerial = 0;
		std::atomic<uint64_t> CompletedSerial{ 0 };
		std::mutex RetirementMutex;
		std::vector<std::pair<uint64_t, std::function<void()>>> Retirements;
		mutable std::mutex ErrorMutex;
		std::vector<std::string> Errors;
		std::shared_ptr<WgpuReadbackMailbox> Readbacks;
	};

	const char* DawnRevision();
	WGPUInstance CreateInstance();
	void ReleaseInstance(WGPUInstance instance);
	std::string ToString(WGPUStringView value);
	bool Wait(WGPUInstance instance, WGPUFuture future);
	bool CreateContext(const RHIWindowInfo& window, WgpuContext& context, std::string& error);
#if PLATFORM_EMSCRIPTEN
	void CreateContextAsync(const RHIWindowInfo& window, WgpuContext& context,
		std::function<void(bool, const std::string&)> callback);
#endif
	void DestroyContext(WgpuContext& context);
	bool BeginFrame(WgpuContext& context);
	bool EndFrame(WgpuContext& context);
	bool SubmitCommands(WgpuContext& context, WGPUCommandEncoder encoder);
	bool Present(WgpuContext& context);
	void RetireDeletedResources(WgpuContext& context);
	void DeferRetirement(WgpuContext& context, uint64_t serial, std::function<void()> release);
	void WaitForQueue(WgpuContext& context);
	bool HasErrors(const WgpuContext& context);
	std::string ErrorText(const WgpuContext& context);
}

#endif
