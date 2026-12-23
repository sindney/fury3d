#include "Fury/RHI/WebGPU/RHIWebGPUDevice.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>

#include "Fury/Log.h"
#include "Fury/AssetBackend.h"
#include "Fury/Platform/PlatformWindow.h"
#include "Fury/RHI/RHIBackend.h"
#include "Fury/RHI/WebGPU/WebGPUCommandList.h"
#include "Fury/RHI/WebGPU/WebGPUGraphicsPipeline.h"
#include "Fury/RHI/WebGPU/WebGPUResources.h"
#include "Fury/RHI/WebGPU/WebGPURenderTargets.h"
#include "Fury/RHI/WebGPU/WebGPUShaderModule.h"
#include "Fury/ShaderCache.h"
#include "Fury/ThreadUtil.h"

namespace
{
	WGPUShaderModule CreateWGSLModule(fury::webgpu::WgpuContext& context, const std::string& source,
		const std::string& name)
	{
		WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
		wgsl.code = { source.data(), source.size() };
		WGPUShaderModuleDescriptor desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
		desc.nextInChain = &wgsl.chain;
		desc.label = { name.data(), name.size() };
		WGPUShaderModule module = wgpuDeviceCreateShaderModule(context.Device, &desc);
		if (module == nullptr) return nullptr;
#if PLATFORM_EMSCRIPTEN
		WGPUCompilationInfoCallbackInfo callback = WGPU_COMPILATION_INFO_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_AllowSpontaneous;
		callback.callback = [](WGPUCompilationInfoRequestStatus, const WGPUCompilationInfo* info,
			void* userdata1, void*)
		{
			std::unique_ptr<std::string> label(static_cast<std::string*>(userdata1));
			if (info == nullptr) return;
			for (size_t i = 0; i < info->messageCount; ++i)
			{
				const auto& message = info->messages[i];
				if (message.type == WGPUCompilationMessageType_Error)
					FURYE << *label << ": " << fury::webgpu::ToString(message.message);
			}
		};
		callback.userdata1 = new std::string(name);
		wgpuShaderModuleGetCompilationInfo(module, callback);
		return module;
#else
		struct CompilationResult
		{
			WGPUCompilationInfoRequestStatus Status = WGPUCompilationInfoRequestStatus_CallbackCancelled;
			std::string Errors;
		} result;
		WGPUCompilationInfoCallbackInfo callback = WGPU_COMPILATION_INFO_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_WaitAnyOnly;
		callback.callback = [](WGPUCompilationInfoRequestStatus status, const WGPUCompilationInfo* info,
			void* userdata1, void*)
		{
			auto* result = static_cast<CompilationResult*>(userdata1);
			result->Status = status;
			if (info == nullptr) return;
			for (size_t i = 0; i < info->messageCount; ++i)
			{
				const auto& message = info->messages[i];
				if (message.type != WGPUCompilationMessageType_Error) continue;
				result->Errors += (result->Errors.empty() ? "" : " | ") + fury::webgpu::ToString(message.message);
			}
		};
		callback.userdata1 = &result;
		if (!fury::webgpu::Wait(context.Instance, wgpuShaderModuleGetCompilationInfo(module, callback))
			|| result.Status != WGPUCompilationInfoRequestStatus_Success || !result.Errors.empty())
		{
			FURYE << name << ": WGSL compilation failed: " << result.Errors;
			wgpuShaderModuleRelease(module);
			return nullptr;
		}
		return module;
#endif
	}
}

namespace fury
{
	RHIWebGPUDevice::RHIWebGPUDevice() = default;

	bool RHIWebGPUDevice::Initialize(const RHIWindowInfo& window, std::string& error)
	{
		return webgpu::CreateContext(window, m_Context, error) && FinishInitialize();
	}

#if PLATFORM_EMSCRIPTEN
	void RHIWebGPUDevice::InitializeAsync(const RHIWindowInfo& window,
		std::function<void(bool, const std::string&)> callback)
	{
		webgpu::CreateContextAsync(window, m_Context,
			[this, callback = std::move(callback)](bool ok, const std::string& error) mutable
			{
				callback(ok && FinishInitialize(), error);
			});
	}
#endif

	bool RHIWebGPUDevice::FinishInitialize()
	{
		m_Caps.NdcDepthZeroToOne = true;
		m_Caps.ClipSpaceYDown = false;
		m_Caps.BackbufferSRGB = false;
		m_Caps.SupportsTexture3D = true;
		m_Caps.SupportsCompressedBC = m_Context.TextureCompressionBC;
		m_Caps.MaxTextureSize = static_cast<int>(m_Context.Limits.maxTextureDimension2D);
		m_Caps.MaxTextureArrayLayers = static_cast<int>(m_Context.Limits.maxTextureArrayLayers);
		m_Caps.MaxPerStageResources = m_Context.Limits.maxSampledTexturesPerShaderStage
			+ m_Context.Limits.maxSamplersPerShaderStage + m_Context.Limits.maxUniformBuffersPerShaderStage;
		m_CommandList = std::make_unique<WebGPUCommandList>(m_Context);
		return true;
	}

	RHIWebGPUDevice::~RHIWebGPUDevice()
	{
		m_CommandList.reset();
		webgpu::DestroyContext(m_Context);
	}

	void RHIWebGPUDevice::SetBackbufferSize(WindowSize size)
	{
		m_Context.DrawableSize = size;
	}

	RHICommandList* RHIWebGPUDevice::GetCommandList()
	{
		return m_CommandList.get();
	}

	void RHIWebGPUDevice::BeginFrame()
	{
		BeginFrameTracking();
		m_CommandList->BeginFrame();
		if (!webgpu::BeginFrame(m_Context))
			FURYE << "WebGPU BeginFrame failed: " << webgpu::ErrorText(m_Context);
	}

	void RHIWebGPUDevice::EndFrame()
	{
		m_CommandList->EndRenderTargets();
		if (!webgpu::EndFrame(m_Context))
			FURYE << "WebGPU EndFrame failed: " << webgpu::ErrorText(m_Context);
	}

	void RHIWebGPUDevice::Present()
	{
		if (!webgpu::Present(m_Context))
			FURYE << "WebGPU Present failed: " << webgpu::ErrorText(m_Context);
	}

	void RHIWebGPUDevice::RetireDeletedResources()
	{
		webgpu::RetireDeletedResources(m_Context);
	}

	RHITextureRef RHIWebGPUDevice::CreateTexture(const RHITextureDesc& desc)
	{
		return fury::CreateTexture(m_Context, desc);
	}

	void RHIWebGPUDevice::UpdateTexture(const RHITextureRef& texture, const void* data, size_t size, int mipLevel, int layer)
	{
		if (texture == nullptr) return;
		fury::UpdateTexture(m_Context, *static_cast<WebGPUTexture*>(texture.get()), data, size, mipLevel, layer);
	}

	void RHIWebGPUDevice::UpdateTextureFloat32(const RHITextureRef& texture, const float* data,
		size_t componentCount, int mipLevel, int layer)
	{
		if (texture == nullptr) return;
		fury::UpdateTextureFloat32(m_Context, *static_cast<WebGPUTexture*>(texture.get()), data, componentCount, mipLevel, layer);
	}

	void RHIWebGPUDevice::GenerateMipmaps(const RHITextureRef& texture)
	{
		m_CommandList->EndRenderTargets();
		if (texture != nullptr) (void)fury::GenerateMipmaps(m_Context, *static_cast<WebGPUTexture*>(texture.get()));
	}

	void RHIWebGPUDevice::UpdateSampler(const RHITextureRef& texture, const RHISamplerDesc& sampler)
	{
		if (texture != nullptr) static_cast<WebGPUTexture*>(texture.get())->UpdateSampler(sampler);
	}

	RHIBufferRef RHIWebGPUDevice::CreateBuffer(const RHIBufferDesc& desc, const void* initialData)
	{
		return fury::CreateBuffer(m_Context, desc, initialData);
	}

	void RHIWebGPUDevice::UpdateBuffer(const RHIBufferRef& buffer, const void* data, size_t size, size_t offset)
	{
		if (buffer == nullptr) return;
		const bool reopen = m_CommandList->HasOpenPass();
		if (reopen) m_CommandList->EndRenderTargets();
		fury::UpdateBuffer(m_Context, *static_cast<WebGPUBuffer*>(buffer.get()), data, size, offset);
		if (reopen) m_CommandList->Clear(ClearMode::NONE, Color(0, 0, 0, 1));
	}

	RHIIndirectBatchRef RHIWebGPUDevice::CreateIndirectBatch(const RHIIndirectBatchDesc& desc)
	{
		(void)desc;
		FURYW << "WebGPU indirect batches are unsupported";
		return nullptr;
	}

	bool RHIWebGPUDevice::ReadbackBuffer(const RHIBufferReadbackRequest& request, RHIBufferReadbackResult& result)
	{
		m_CommandList->EndRenderTargets();
		return fury::ReadbackBuffer(m_Context, request, result);
	}

	std::uint64_t RHIWebGPUDevice::RequestReadback(const RHIReadbackRequest& request)
	{
		return fury::RequestReadback(m_Context, request);
	}

	bool RHIWebGPUDevice::TakeReadbackResult(std::uint64_t id, RHIReadbackResult& result)
	{
		return fury::TakeReadbackResult(m_Context, id, result);
	}

	RHIShaderModuleRef RHIWebGPUDevice::CreateShaderModule(const std::string& name,
		const RHIShaderBlob& vertex, const RHIShaderBlob& fragment, const RHIShaderBlob& geometry)
	{
		if (!geometry.Data.empty())
		{
			FURYW << name << ": WebGPU geometry stages are unsupported";
			return nullptr;
		}
		if (!vertex.IsSource || !fragment.IsSource)
		{
			FURYE << name << ": WebGPU requires GLSL lookup keys with cooked WGSL/reflection";
			return nullptr;
		}
		ShaderCompileInput input;
		input.name = name;
		input.sourcePath = vertex.SourcePath;
		input.vertexSource.assign(vertex.Data.begin(), vertex.Data.end());
		input.fragmentSource.assign(fragment.Data.begin(), fragment.Data.end());
		input.defines = vertex.Defines;
		ShaderModuleCompile compiled;
		bool cacheHit = false;
		std::string error;
		if (!CompileOrLoadWebGPUShader(input, compiled, &cacheHit, error))
		{
			FURYE << name << ": " << error;
			return nullptr;
		}
		WGPUShaderModule vertexModule = CreateWGSLModule(m_Context, compiled.vertex.wgsl, name + ".vert");
		WGPUShaderModule fragmentModule = CreateWGSLModule(m_Context, compiled.fragment.wgsl, name + ".frag");
		if (vertexModule == nullptr || fragmentModule == nullptr)
		{
			if (vertexModule != nullptr) wgpuShaderModuleRelease(vertexModule);
			if (fragmentModule != nullptr) wgpuShaderModuleRelease(fragmentModule);
			return nullptr;
		}
		FURYD << name << ": WebGPU shader " << (cacheHit ? "DDC/pak hit" : "compiled");
		return std::make_shared<WebGPUShaderModule>(m_Context, compiled, vertexModule, fragmentModule);
	}

	RHIShaderModuleRef RHIWebGPUDevice::CreateComputeModule(const std::string& name, const RHIShaderBlob& compute)
	{
		(void)compute;
		FURYW << name << ": compute shaders are unsupported on WebGPU";
		return nullptr;
	}

	RHIGraphicsPipelineRef RHIWebGPUDevice::CreateGraphicsPipeline(const RHIGraphicsPipelineDesc& desc,
		const RHIShaderModuleRef& shaders)
	{
		return shaders != nullptr && shaders->IsValid() ? std::make_shared<WebGPUGraphicsPipeline>(desc, shaders) : nullptr;
	}

	RHIRenderTargetSetRef RHIWebGPUDevice::CreateRenderTargetSet(const RHIRenderTargetSetDesc& desc)
	{
		return fury::CreateRenderTargetSet(m_Context, desc);
	}

	bool RHIWebGPUDevice::Readback(const RHITextureRef& texture, RHIPixelData& out)
	{
		m_CommandList->EndRenderTargets();
		return texture != nullptr && fury::ReadbackTexture(m_Context, *static_cast<WebGPUTexture*>(texture.get()), out);
	}

	bool RHIWebGPUDevice::ReadbackBackbuffer(RHIPixelData& out)
	{
		m_CommandList->EndRenderTargets();
		const bool result = fury::ReadbackBackbuffer(m_Context, out);
		if (webgpu::HasErrors(m_Context)) FURYE << "WebGPU diagnostics: " << webgpu::ErrorText(m_Context);
		return result;
	}

	bool RHIWebGPUDevice::ReadbackPixelUInt(const RHITextureRef& texture, int x, int y, unsigned int& out)
	{
		if (texture == nullptr || x < 0 || y < 0) return false;
		RHIPixelData pixels;
		if (!fury::ReadbackTexture(m_Context, *static_cast<WebGPUTexture*>(texture.get()), pixels)
			|| pixels.Format != TextureFormat::R32UI || x >= pixels.Width || y >= pixels.Height)
			return false;
		const size_t offset = (static_cast<size_t>(y) * pixels.Width + x) * sizeof(unsigned int);
		if (offset + sizeof(unsigned int) > pixels.Pixels.size()) return false;
		std::memcpy(&out, pixels.Pixels.data() + offset, sizeof(unsigned int));
		return true;
	}

	bool RHIWebGPUDevice::ProbeActiveDevice(int width, int height)
	{
		RHITextureDesc textureDesc;
		textureDesc.Name = "WebGPU startup probe";
		textureDesc.Width = textureDesc.Height = 64;
		auto texture = CreateTexture(textureDesc);
		std::vector<unsigned char> pixels(64 * 64 * 4, 255);
		UpdateTexture(texture, pixels.data(), pixels.size(), 0, -1);
		const char* source = R"(
struct VertexOutput { @builtin(position) position: vec4f, };
@vertex fn vs(@location(0) position: vec3f) -> VertexOutput {
	var out: VertexOutput;
	out.position = vec4f(position, 1.0);
	return out;
}
@fragment fn fs() -> @location(0) vec4f { return vec4f(0.0, 1.0, 0.0, 1.0); }
)";
		WGPUShaderModule vertex = CreateWGSLModule(m_Context, source, "WebGPU startup vertex");
		WGPUShaderModule fragment = CreateWGSLModule(m_Context, source, "WebGPU startup fragment");
		ShaderModuleCompile compiled;
		compiled.ok = vertex != nullptr && fragment != nullptr && texture != nullptr;
		compiled.vertex.wgsl = source;
		compiled.fragment.wgsl = source;
		compiled.vertex.wgslEntryPoint = "vs";
		compiled.fragment.wgslEntryPoint = "fs";
		auto module = std::make_shared<WebGPUShaderModule>(m_Context, compiled, vertex, fragment);
		RHIGraphicsPipelineDesc pipelineDesc;
		pipelineDesc.Name = "WebGPU startup probe";
		pipelineDesc.DepthTest = false;
		pipelineDesc.DepthWrite = false;
		RHIVertexAttribute position;
		position.Name = "position";
		position.Format = RHIVertexFormat::FLOAT3;
		position.Location = 0;
		position.Stride = 12;
		pipelineDesc.VertexAttributes.push_back(position);
		auto pipeline = CreateGraphicsPipeline(pipelineDesc, module);
		const float vertices[] = { -1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f };
		RHIBufferDesc bufferDesc;
		bufferDesc.Name = "WebGPU startup vertices";
		bufferDesc.Size = sizeof(vertices);
		auto buffer = CreateBuffer(bufferDesc, vertices);
		bool valid = compiled.ok && module->IsValid() && pipeline != nullptr && buffer != nullptr;
		BeginFrame();
		auto* cmd = GetCommandList();
		cmd->BeginBackbuffer(width, height, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(pipeline);
		cmd->SetVertexBuffer(buffer);
		cmd->Draw(3);
		cmd->EndRenderTargets();
		EndFrame();
		RHIPixelData readback;
#if !PLATFORM_EMSCRIPTEN
		valid = valid && ReadbackBackbuffer(readback) && readback.Pixels.size() >= 4;
		if (valid)
		{
			const size_t center = (static_cast<size_t>(readback.Height / 2) * readback.Width + readback.Width / 2) * 4;
			valid = readback.Pixels[center] == 0 && readback.Pixels[center + 1] == 255
				&& readback.Pixels[center + 2] == 0 && readback.Pixels[center + 3] == 255;
		}
#endif
		Present();
		webgpu::WaitForQueue(m_Context);
		const bool errors = webgpu::HasErrors(m_Context);
		if (!valid || errors)
		{
			FURYE << "WebGPU startup probe failed: valid=" << valid << " pixels=" << readback.Pixels.size()
				<< " diagnostics=" << webgpu::ErrorText(m_Context);
			if (readback.Pixels.size() >= 4)
			{
				const size_t center = (static_cast<size_t>(readback.Height / 2) * readback.Width + readback.Width / 2) * 4;
				FURYE << "WebGPU startup center RGBA=" << static_cast<int>(readback.Pixels[center]) << ","
					<< static_cast<int>(readback.Pixels[center + 1]) << "," << static_cast<int>(readback.Pixels[center + 2])
					<< "," << static_cast<int>(readback.Pixels[center + 3]);
			}
		}
		return valid && !errors;
	}

	RHIDevice* CreateWebGPUDevice(const RHIWindowInfo& window)
	{
		auto device = std::make_unique<RHIWebGPUDevice>();
		std::string error;
		if (!device->Initialize(window, error))
		{
			FURYE << "WebGPU initialization failed: " << error;
			const std::string details = webgpu::ErrorText(device->GetContext());
			if (!details.empty()) FURYE << "WebGPU diagnostics: " << details;
			return nullptr;
		}
		return device.release();
	}

	int RunWebGPUDeviceSmoke(PlatformWindow& window)
	{
		Log<0>::Initialize(LogLevel::WARN, nullptr, true, Formatter::Simple, false);
		RHIWindowInfo info;
		info.NativeWindow = window.GetNativeWindowDesc();
		info.LogicalSize = window.GetSize();
		info.DrawableSize = window.GetDrawableSize();
		info.DisplayScale = window.GetDisplayScale();
		RHIDevice* device = RHI::CreateDevice(RHIBackend::WEBGPU, info);
		if (device == nullptr)
			return 1;
		auto* webgpuDevice = static_cast<RHIWebGPUDevice*>(device);
		bool valid = device->GetBackend() == RHIBackend::WEBGPU
			&& device->GetCapabilities().NdcDepthZeroToOne;
		for (int frame = 0; frame < 2; ++frame)
		{
			if (frame == 1)
			{
				device->SetBackbufferSize({ 128, 128 });
				auto& context = webgpuDevice->GetContext();
				if (context.SurfaceConfigured) wgpuSurfaceUnconfigure(context.Surface);
				context.SurfaceConfigured = false;
			}
			device->BeginFrame();
			device->EndFrame();
			device->Present();
			device->RetireDeletedResources();
		}
		const auto& context = webgpuDevice->GetContext();
		valid = valid && context.Surface != nullptr && context.SurfaceFormat != WGPUTextureFormat_Undefined
			&& context.Backbuffer == nullptr && !context.FrameActive && !webgpu::HasErrors(context);
		std::cout << "webgpu-device-smoke: backend=" << RHI::BackendToString(device->GetBackend())
			<< " format=" << context.SurfaceFormat << " uniform_alignment=" << context.Limits.minUniformBufferOffsetAlignment
			<< " validation_errors=" << (webgpu::HasErrors(context) ? 1 : 0) << (valid ? " PASS\n" : " FAIL\n");
		RHI::DestroyDevice();
		return valid ? 0 : 1;
	}

	int RunWebGPUShaderSmoke(PlatformWindow& window)
	{
		Log<0>::Initialize(LogLevel::DBUG, nullptr, true, Formatter::Simple, false);
		if (const char* pak = std::getenv("FURY_WEBGPU_PAK"))
		{
			std::string mountError;
			if (!AssetBackend::MountPak(pak, mountError))
			{
				std::cerr << "webgpu-shader-smoke: pak mount failed: " << mountError << "\n";
				return 1;
			}
		}
		RHIWindowInfo info;
		info.NativeWindow = window.GetNativeWindowDesc();
		info.LogicalSize = window.GetSize();
		info.DrawableSize = window.GetDrawableSize();
		info.DisplayScale = window.GetDisplayScale();
		RHIDevice* device = RHI::CreateDevice(RHIBackend::WEBGPU, info);
		if (device == nullptr) return 1;
		std::string source;
		std::string error;
		const bool loaded = LoadShaderSource("Resource/Shader/GameUI.glsl", source, error);
		const int compilerBefore = g_ShaderCompilerInvocations;
		RHIShaderModuleRef module;
		if (loaded)
		{
			RHIShaderBlob vertex, fragment;
			const std::string vertexText = BuildShaderStageSource(source, "VERTEX_SHADER", {}, false, WITH_DBG_OVERLAY != 0);
			const std::string fragmentText = BuildShaderStageSource(source, "FRAGMENT_SHADER", {}, false, WITH_DBG_OVERLAY != 0);
			vertex.Data.assign(vertexText.begin(), vertexText.end());
			fragment.Data.assign(fragmentText.begin(), fragmentText.end());
			vertex.IsSource = fragment.IsSource = true;
			module = device->CreateShaderModule("Resource/Shader/GameUI.glsl", vertex, fragment, {});
		}
		bool valid = loaded && module != nullptr && module->IsValid() && g_ShaderCompilerInvocations == compilerBefore;
		if (valid)
		{
			auto* wgslModule = static_cast<WebGPUShaderModule*>(module.get());
			valid = std::string(wgslModule->GetVertexEntry(false)) == "main"
				&& std::string(wgslModule->GetVertexEntry(true)) == "main_offscreen"
				&& wgslModule->ResolveAttribLocation("inPos") == 0
				&& wgslModule->ResolveAttribLocation("inColor") == 1
				&& wgslModule->ResolveAttribLocation("inUV") == 2
				&& wgslModule->ResolveUniform("uViewport") >= 0;
		}
		int stageArtifacts = 0;
		int reflectionArtifacts = 0;
		if (AssetBackend::HasMountedPak())
		{
			for (const auto& key : AssetBackend::ListPackedKeys("DDC/"))
			{
				const bool wgsl = key.size() >= 5 && key.compare(key.size() - 5, 5, ".wgsl") == 0;
				const bool reflection = key.size() >= 5 && key.compare(key.size() - 5, 5, ".refl") == 0;
				if (!wgsl && !reflection) continue;
				std::vector<unsigned char> bytes;
				if (!AssetBackend::ReadPackedBytes(key, bytes) || bytes.empty())
				{
					valid = false;
					continue;
				}
				if (wgsl) ++stageArtifacts;
				else ++reflectionArtifacts;
			}
			valid = valid && stageArtifacts > 0 && stageArtifacts == reflectionArtifacts * 2;
		}
		std::cout << "webgpu-shader-smoke: loaded=" << loaded << " compiler_invocations="
			<< (g_ShaderCompilerInvocations - compilerBefore) << " stage_artifacts=" << stageArtifacts
			<< " reflection_artifacts=" << reflectionArtifacts << (valid ? " PASS\n" : " FAIL\n");
		if (module != nullptr)
		{
			auto* wgslModule = static_cast<WebGPUShaderModule*>(module.get());
			std::cout << "webgpu-shader-smoke: valid=" << module->IsValid()
				<< " entry=" << wgslModule->GetVertexEntry(false)
				<< " offscreen=" << wgslModule->GetVertexEntry(true)
				<< " pos=" << wgslModule->ResolveAttribLocation("inPos")
				<< " color=" << wgslModule->ResolveAttribLocation("inColor")
				<< " uv=" << wgslModule->ResolveAttribLocation("inUV")
				<< " viewport=" << wgslModule->ResolveUniform("uViewport") << "\n";
		}
		RHI::DestroyDevice();
		AssetBackend::UnmountAll();
		return valid ? 0 : 1;
	}

	int RunWebGPUResourceSmoke(PlatformWindow& window)
	{
		ThreadUtil::Initialize(0);
		ThreadUtil::Instance()->SetMainThread();
		Log<0>::Initialize(LogLevel::DBUG, nullptr, true, Formatter::Simple, false);
		RHIWindowInfo info;
		info.NativeWindow = window.GetNativeWindowDesc();
		info.LogicalSize = window.GetSize();
		info.DrawableSize = window.GetDrawableSize();
		info.DisplayScale = window.GetDisplayScale();
		RHIDevice* device = RHI::CreateDevice(RHIBackend::WEBGPU, info);
		if (device == nullptr) return 1;
		bool valid = true;
		bool mrtClear = false, mrtKeep = false, colorDepth = false, depthOnly = false;
		bool layerSelect = false, cubeSelect = false, sliceSelect = false;
		bool copy3d = false, copyCube = false, copyMismatch = false, ds24 = true;
		bool compressed = false;
		auto green = [](const RHIPixelData& pixels) {
			if (pixels.Pixels.size() < 4) return false;
			for (size_t i = 0; i + 3 < pixels.Pixels.size(); i += 4)
				if (pixels.Pixels[i] != 0 || pixels.Pixels[i + 1] != 255 || pixels.Pixels[i + 2] != 0
					|| pixels.Pixels[i + 3] != 255) return false;
			return true;
		};
		auto solid = [](const RHIPixelData& pixels, unsigned char r, unsigned char g, unsigned char b, unsigned char a) {
			if (pixels.Pixels.size() < 4) return false;
			for (size_t i = 0; i + 3 < pixels.Pixels.size(); i += 4)
				if (pixels.Pixels[i] != r || pixels.Pixels[i + 1] != g || pixels.Pixels[i + 2] != b
					|| pixels.Pixels[i + 3] != a) return false;
			return true;
		};
		auto sliceSolid = [&solid](const RHIPixelData& pixels, int slice, unsigned char r, unsigned char g,
			unsigned char b, unsigned char a) {
			if (pixels.Pixels.size() < 4 || slice < 0 || slice >= pixels.Depth) return false;
			const size_t sliceBytes = static_cast<size_t>(pixels.Width) * pixels.Height * 4;
			RHIPixelData view = pixels;
			view.Pixels.assign(pixels.Pixels.begin() + slice * sliceBytes,
				pixels.Pixels.begin() + (slice + 1) * sliceBytes);
			return solid(view, r, g, b, a);
		};
		auto markedSlices = [](int slices, std::vector<unsigned char>& out) {
			out.resize(static_cast<size_t>(slices) * 4 * 4 * 4);
			for (int slice = 0; slice < slices; ++slice)
				for (size_t i = 0; i < 4 * 4 * 4; i += 4)
				{
					const size_t at = static_cast<size_t>(slice) * 4 * 4 * 4 + i;
					out[at] = static_cast<unsigned char>(17 + slice * 31);
					out[at + 1] = static_cast<unsigned char>(211 - slice * 23);
					out[at + 2] = 42; out[at + 3] = 255;
				}
		};
		auto markerR = [](int slice) { return static_cast<unsigned char>(17 + slice * 31); };
		auto markerG = [](int slice) { return static_cast<unsigned char>(211 - slice * 23); };
		webgpu::WgpuContext& context = static_cast<RHIWebGPUDevice*>(device)->GetContext();
		RHICommandList* cmd = device->GetCommandList();
		RHIPixelData rgbRead, rgbCopyRead, mipRead1, mipRead2, arrayRead, volumeRead;
		RHIBufferReadbackResult bufferRead;
		{
			RHITextureDesc rgbDesc;
			rgbDesc.Name = "rgb-upload";
			rgbDesc.Width = rgbDesc.Height = 2;
			rgbDesc.Format = TextureFormat::RGB8;
			auto rgb = device->CreateTexture(rgbDesc);
			const unsigned char rgbPixels[] = {
				255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255 };
			device->UpdateTexture(rgb, rgbPixels, sizeof(rgbPixels));
			valid = valid && rgb != nullptr && device->Readback(rgb, rgbRead)
				&& rgbRead.Pixels.size() == sizeof(rgbPixels)
				&& std::memcmp(rgbRead.Pixels.data(), rgbPixels, sizeof(rgbPixels)) == 0;
			auto rgbCopy = device->CreateTexture(rgbDesc);
			valid = valid && rgbCopy != nullptr && CopyTexture(static_cast<RHIWebGPUDevice*>(device)->GetContext(),
				*static_cast<WebGPUTexture*>(rgb.get()), *static_cast<WebGPUTexture*>(rgbCopy.get()));
			valid = valid && device->Readback(rgbCopy, rgbCopyRead)
				&& std::memcmp(rgbCopyRead.Pixels.data(), rgbPixels, sizeof(rgbPixels)) == 0;

			RHITextureDesc bcDesc;
			bcDesc.Name = "bc1-odd-size";
			bcDesc.Width = bcDesc.Height = 37;
			bcDesc.Format = TextureFormat::BC1_UNORM;
			bcDesc.MipLevels = 2;
			auto bc = device->CreateTexture(bcDesc);
			std::vector<unsigned char> bcBase(10 * 10 * 8, 0x7f);
			std::vector<unsigned char> bcMip(5 * 5 * 8, 0x3f);
			device->UpdateTexture(bc, bcBase.data(), bcBase.size(), 0);
			device->UpdateTexture(bc, bcMip.data(), bcMip.size(), 1);
			compressed = bc != nullptr;

			RHITextureDesc mipDesc;
			mipDesc.Name = "mip-color";
			mipDesc.Width = mipDesc.Height = 4;
			mipDesc.Format = TextureFormat::RGBA8;
			mipDesc.MipLevels = 3;
			auto mip = device->CreateTexture(mipDesc);
			std::vector<unsigned char> greenPixels(4 * 4 * 4);
			for (size_t i = 0; i < greenPixels.size(); i += 4) greenPixels[i + 1] = greenPixels[i + 3] = 255;
			device->UpdateTexture(mip, greenPixels.data(), greenPixels.size());
			device->GenerateMipmaps(mip);
			valid = valid && mip != nullptr && fury::ReadbackTexture(static_cast<RHIWebGPUDevice*>(device)->GetContext(),
				*static_cast<WebGPUTexture*>(mip.get()), mipRead1, 1) && green(mipRead1)
				&& fury::ReadbackTexture(static_cast<RHIWebGPUDevice*>(device)->GetContext(),
					*static_cast<WebGPUTexture*>(mip.get()), mipRead2, 2) && green(mipRead2);

			RHITextureDesc arrayDesc = mipDesc;
			arrayDesc.Name = "mip-array";
			arrayDesc.Type = TextureType::TEXTURE_2D_ARRAY;
			arrayDesc.Width = arrayDesc.Height = 2;
			arrayDesc.Depth = 2;
			arrayDesc.MipLevels = 2;
			auto array = device->CreateTexture(arrayDesc);
			device->UpdateTexture(array, greenPixels.data(), greenPixels.size());
			device->GenerateMipmaps(array);
			valid = valid && array != nullptr && fury::ReadbackTexture(static_cast<RHIWebGPUDevice*>(device)->GetContext(),
				*static_cast<WebGPUTexture*>(array.get()), arrayRead, 1)
				&& arrayRead.Depth == 2 && green(arrayRead);

			RHITextureDesc volumeDesc = arrayDesc;
			volumeDesc.Name = "mip-volume";
			volumeDesc.Type = TextureType::TEXTURE_3D;
			auto volume = device->CreateTexture(volumeDesc);
			device->UpdateTexture(volume, greenPixels.data(), greenPixels.size());
			device->GenerateMipmaps(volume);
			valid = valid && volume != nullptr && fury::ReadbackTexture(static_cast<RHIWebGPUDevice*>(device)->GetContext(),
				*static_cast<WebGPUTexture*>(volume.get()), volumeRead, 1)
				&& volumeRead.Depth == 1 && green(volumeRead);

			RHITextureDesc depthDesc = arrayDesc;
			depthDesc.Name = "target-depth";
			depthDesc.Type = TextureType::TEXTURE_2D;
			depthDesc.Format = TextureFormat::DEPTH32F;
			auto depth = device->CreateTexture(depthDesc);
			RHIRenderTargetSetDesc targetDesc;
			targetDesc.Colors.push_back({ array, 0, -1, -1 });
			targetDesc.Colors.push_back({ array, 0, -1, -1 });
			targetDesc.HasDepth = true;
			targetDesc.Depth = { depth, 0, -1, -1 };
			auto targets = device->CreateRenderTargetSet(targetDesc);
			valid = valid && targets != nullptr && targets->GetColorCount() == 2 && depth != nullptr;
			if (targets != nullptr)
			{
				targets->SetAttachmentLayer(0, 1);
				valid = valid && static_cast<WebGPURenderTargetSet*>(targets.get())->GetColors()[0].View != nullptr;
			}

			const uint32_t initial[] = { 1, 2, 3, 4 };
			RHIBufferDesc bufferDesc;
			bufferDesc.Name = "dynamic-buffer";
			bufferDesc.Type = RHIBufferType::VERTEX;
			bufferDesc.Usage = RHIBufferUsage::DYNAMIC;
			bufferDesc.Size = sizeof(initial);
			auto buffer = device->CreateBuffer(bufferDesc, initial);
			const uint32_t replacement[] = { 5, 6, 7, 8 };
			device->UpdateBuffer(buffer, replacement, sizeof(replacement));
			const uint32_t partial = 9;
			device->UpdateBuffer(buffer, &partial, sizeof(partial), sizeof(uint32_t));
			RHIBufferReadbackRequest request{ buffer, 0, sizeof(replacement), 1 };
			const uint32_t expected[] = { 5, 9, 7, 8 };
			valid = valid && buffer != nullptr && device->ReadbackBuffer(request, bufferRead)
				&& bufferRead.Bytes.size() == sizeof(expected)
				&& std::memcmp(bufferRead.Bytes.data(), expected, sizeof(expected)) == 0;

			RHITextureDesc mrtDesc;
			mrtDesc.Name = "mrt-a";
			mrtDesc.Width = mrtDesc.Height = 4;
			mrtDesc.Format = TextureFormat::RGBA8;
			auto mrtA = device->CreateTexture(mrtDesc);
			mrtDesc.Name = "mrt-b";
			auto mrtB = device->CreateTexture(mrtDesc);
			RHIRenderTargetSetDesc mrtTargetDesc;
			mrtTargetDesc.Colors.push_back({ mrtA, 0, -1, -1 });
			mrtTargetDesc.Colors.push_back({ mrtB, 0, -1, -1 });
			auto mrtTargets = device->CreateRenderTargetSet(mrtTargetDesc);
			device->BeginFrame();
			cmd->BeginRenderTargets(mrtTargets, ClearMode::COLOR, Color(1.0f, 0.0f, 1.0f, 1.0f));
			cmd->EndRenderTargets();
			device->EndFrame();
			RHIPixelData mrtReadA, mrtReadB;
			mrtClear = mrtA != nullptr && mrtB != nullptr && mrtTargets != nullptr
				&& device->Readback(mrtA, mrtReadA) && device->Readback(mrtB, mrtReadB)
				&& solid(mrtReadA, 255, 0, 255, 255) && solid(mrtReadB, 255, 0, 255, 255);
			device->BeginFrame();
			cmd->BeginRenderTargets(mrtTargets, ClearMode::NONE, Color(0, 0, 0, 1));
			cmd->EndRenderTargets();
			device->EndFrame();
			RHIPixelData mrtKeepA, mrtKeepB;
			mrtKeep = mrtClear && device->Readback(mrtA, mrtKeepA) && device->Readback(mrtB, mrtKeepB)
				&& solid(mrtKeepA, 255, 0, 255, 255) && solid(mrtKeepB, 255, 0, 255, 255);

			RHITextureDesc cdColorDesc;
			cdColorDesc.Name = "cd-color";
			cdColorDesc.Width = cdColorDesc.Height = 4;
			cdColorDesc.Format = TextureFormat::RGBA8;
			auto cdColor = device->CreateTexture(cdColorDesc);
			RHITextureDesc cdDepthDesc;
			cdDepthDesc.Name = "cd-depth";
			cdDepthDesc.Width = cdDepthDesc.Height = 4;
			cdDepthDesc.Format = TextureFormat::DEPTH32F;
			auto cdDepth = device->CreateTexture(cdDepthDesc);
			RHIRenderTargetSetDesc cdTargetDesc;
			cdTargetDesc.Colors.push_back({ cdColor, 0, -1, -1 });
			cdTargetDesc.HasDepth = true;
			cdTargetDesc.Depth = { cdDepth, 0, -1, -1 };
			auto cdTargets = device->CreateRenderTargetSet(cdTargetDesc);
			device->BeginFrame();
			cmd->BeginRenderTargets(cdTargets, ClearMode::COLOR_DEPTH, Color(0.0f, 1.0f, 1.0f, 1.0f));
			cmd->EndRenderTargets();
			device->EndFrame();
			RHIPixelData cdColorRead, cdDepthRead;
			colorDepth = cdColor != nullptr && cdDepth != nullptr && cdTargets != nullptr
				&& device->Readback(cdColor, cdColorRead) && solid(cdColorRead, 0, 255, 255, 255)
				&& device->Readback(cdDepth, cdDepthRead) && cdDepthRead.Format == TextureFormat::DEPTH32F
				&& cdDepthRead.Pixels.size() == 4 * 4 * 4;
			if (colorDepth)
				for (size_t i = 0; i + 3 < cdDepthRead.Pixels.size(); i += 4)
				{
					float depth = 0.0f;
					std::memcpy(&depth, cdDepthRead.Pixels.data() + i, sizeof(depth));
					if (depth != 1.0f) { colorDepth = false; break; }
				}

			RHITextureDesc doDepthDesc = cdDepthDesc;
			doDepthDesc.Name = "do-depth";
			auto doDepth = device->CreateTexture(doDepthDesc);
			RHIRenderTargetSetDesc doTargetDesc;
			doTargetDesc.HasDepth = true;
			doTargetDesc.Depth = { doDepth, 0, -1, -1 };
			auto doTargets = device->CreateRenderTargetSet(doTargetDesc);
			device->BeginFrame();
			cmd->BeginRenderTargets(doTargets, ClearMode::DEPTH, Color(0, 0, 0, 1));
			cmd->EndRenderTargets();
			device->EndFrame();
			RHIPixelData doDepthRead;
			depthOnly = doDepth != nullptr && doTargets != nullptr && doTargets->GetColorCount() == 0
				&& device->Readback(doDepth, doDepthRead) && doDepthRead.Pixels.size() == 4 * 4 * 4;
			if (depthOnly)
				for (size_t i = 0; i + 3 < doDepthRead.Pixels.size(); i += 4)
				{
					float depth = 0.0f;
					std::memcpy(&depth, doDepthRead.Pixels.data() + i, sizeof(depth));
					if (depth != 1.0f) { depthOnly = false; break; }
				}

			RHITextureDesc layerDesc;
			layerDesc.Name = "layer-array";
			layerDesc.Type = TextureType::TEXTURE_2D_ARRAY;
			layerDesc.Width = layerDesc.Height = 4;
			layerDesc.Depth = 3;
			layerDesc.Format = TextureFormat::RGBA8;
			auto layerTex = device->CreateTexture(layerDesc);
			std::vector<unsigned char> layerPixels;
			markedSlices(3, layerPixels);
			device->UpdateTexture(layerTex, layerPixels.data(), layerPixels.size());
			RHIRenderTargetSetDesc layerTargetDesc;
			layerTargetDesc.Colors.push_back({ layerTex, 0, -1, -1 });
			auto layerTargets = device->CreateRenderTargetSet(layerTargetDesc);
			if (layerTargets != nullptr) layerTargets->SetAttachmentLayer(0, 1);
			device->BeginFrame();
			cmd->BeginRenderTargets(layerTargets, ClearMode::COLOR, Color(1.0f, 1.0f, 0.0f, 1.0f));
			cmd->EndRenderTargets();
			device->EndFrame();
			RHIPixelData layerRead;
			layerSelect = layerTex != nullptr && layerTargets != nullptr
				&& static_cast<WebGPURenderTargetSet*>(layerTargets.get())->GetColors()[0].View != nullptr
				&& device->Readback(layerTex, layerRead) && layerRead.Depth == 3
				&& sliceSolid(layerRead, 1, 255, 255, 0, 255)
				&& sliceSolid(layerRead, 0, markerR(0), markerG(0), 42, 255)
				&& sliceSolid(layerRead, 2, markerR(2), markerG(2), 42, 255);

			RHITextureDesc cubeDesc;
			cubeDesc.Name = "face-cube";
			cubeDesc.Type = TextureType::TEXTURE_CUBE_MAP;
			cubeDesc.Width = cubeDesc.Height = 4;
			cubeDesc.Depth = 6;
			cubeDesc.Format = TextureFormat::RGBA8;
			auto cubeTex = device->CreateTexture(cubeDesc);
			std::vector<unsigned char> cubePixels;
			markedSlices(6, cubePixels);
			device->UpdateTexture(cubeTex, cubePixels.data(), cubePixels.size());
			RHIRenderTargetSetDesc cubeTargetDesc;
			cubeTargetDesc.Colors.push_back({ cubeTex, 0, -1, -1 });
			auto cubeTargets = device->CreateRenderTargetSet(cubeTargetDesc);
			if (cubeTargets != nullptr) cubeTargets->SetAttachmentCubeFace(0, 4);
			device->BeginFrame();
			cmd->BeginRenderTargets(cubeTargets, ClearMode::COLOR, Color(0.0f, 0.0f, 1.0f, 1.0f));
			cmd->EndRenderTargets();
			device->EndFrame();
			RHIPixelData cubeRead;
			cubeSelect = cubeTex != nullptr && cubeTargets != nullptr
				&& static_cast<WebGPURenderTargetSet*>(cubeTargets.get())->GetColors()[0].View != nullptr
				&& device->Readback(cubeTex, cubeRead) && cubeRead.Depth == 6
				&& sliceSolid(cubeRead, 4, 0, 0, 255, 255)
				&& sliceSolid(cubeRead, 0, markerR(0), markerG(0), 42, 255)
				&& sliceSolid(cubeRead, 5, markerR(5), markerG(5), 42, 255);

			RHITextureDesc sliceDesc;
			sliceDesc.Name = "slice-volume";
			sliceDesc.Type = TextureType::TEXTURE_3D;
			sliceDesc.Width = sliceDesc.Height = 4;
			sliceDesc.Depth = 4;
			sliceDesc.Format = TextureFormat::RGBA8;
			auto sliceTex = device->CreateTexture(sliceDesc);
			std::vector<unsigned char> slicePixels;
			markedSlices(4, slicePixels);
			device->UpdateTexture(sliceTex, slicePixels.data(), slicePixels.size());
			RHIRenderTargetSetDesc sliceTargetDesc;
			sliceTargetDesc.Colors.push_back({ sliceTex, 0, -1, -1 });
			auto sliceTargets = device->CreateRenderTargetSet(sliceTargetDesc);
			if (sliceTargets != nullptr) sliceTargets->SetAttachmentLayer(0, 2);
			device->BeginFrame();
			cmd->BeginRenderTargets(sliceTargets, ClearMode::COLOR, Color(0.0f, 1.0f, 0.0f, 1.0f));
			cmd->EndRenderTargets();
			device->EndFrame();
			RHIPixelData sliceRead;
			sliceSelect = sliceTex != nullptr && sliceTargets != nullptr
				&& device->Readback(sliceTex, sliceRead) && sliceRead.Depth == 4
				&& sliceSolid(sliceRead, 2, 0, 255, 0, 255)
				&& sliceSolid(sliceRead, 0, markerR(0), markerG(0), 42, 255)
				&& sliceSolid(sliceRead, 3, markerR(3), markerG(3), 42, 255);

			RHITextureDesc copy3dDesc;
			copy3dDesc.Name = "copy-3d-src";
			copy3dDesc.Type = TextureType::TEXTURE_3D;
			copy3dDesc.Width = copy3dDesc.Height = 4;
			copy3dDesc.Depth = 4;
			copy3dDesc.Format = TextureFormat::RGBA8;
			auto copySrc3d = device->CreateTexture(copy3dDesc);
			std::vector<unsigned char> copy3dPixels;
			markedSlices(4, copy3dPixels);
			device->UpdateTexture(copySrc3d, copy3dPixels.data(), copy3dPixels.size());
			copy3dDesc.Name = "copy-3d-dst";
			auto copyDst3d = device->CreateTexture(copy3dDesc);
			copy3d = copySrc3d != nullptr && copyDst3d != nullptr
				&& CopyTexture(context, *static_cast<WebGPUTexture*>(copySrc3d.get()),
					*static_cast<WebGPUTexture*>(copyDst3d.get()));
			RHIPixelData copy3dRead;
			copy3d = copy3d && device->Readback(copyDst3d, copy3dRead) && copy3dRead.Depth == 4
				&& sliceSolid(copy3dRead, 0, markerR(0), markerG(0), 42, 255)
				&& sliceSolid(copy3dRead, 1, markerR(1), markerG(1), 42, 255)
				&& sliceSolid(copy3dRead, 2, markerR(2), markerG(2), 42, 255)
				&& sliceSolid(copy3dRead, 3, markerR(3), markerG(3), 42, 255);

			cubeDesc.Name = "copy-cube-src";
			auto copySrcCube = device->CreateTexture(cubeDesc);
			device->UpdateTexture(copySrcCube, cubePixels.data(), cubePixels.size());
			cubeDesc.Name = "copy-cube-dst";
			auto copyDstCube = device->CreateTexture(cubeDesc);
			copyCube = copySrcCube != nullptr && copyDstCube != nullptr
				&& CopyTexture(context, *static_cast<WebGPUTexture*>(copySrcCube.get()),
					*static_cast<WebGPUTexture*>(copyDstCube.get()));
			RHIPixelData copyCubeRead;
			copyCube = copyCube && device->Readback(copyDstCube, copyCubeRead) && copyCubeRead.Depth == 6
				&& sliceSolid(copyCubeRead, 2, markerR(2), markerG(2), 42, 255)
				&& sliceSolid(copyCubeRead, 5, markerR(5), markerG(5), 42, 255);

			RHITextureDesc copyBadDesc = copy3dDesc;
			copyBadDesc.Name = "copy-3d-bad";
			copyBadDesc.Depth = 5;
			auto copyBad = device->CreateTexture(copyBadDesc);
			copyMismatch = copyBad != nullptr && !CopyTexture(context,
				*static_cast<WebGPUTexture*>(copySrc3d.get()), *static_cast<WebGPUTexture*>(copyBad.get()));

			if (context.Depth32FloatStencil8)
			{
				RHITextureDesc dsDesc;
				dsDesc.Name = "ds24-target";
				dsDesc.Width = dsDesc.Height = 4;
				dsDesc.Format = TextureFormat::DEPTH24_STENCIL8;
				auto dsTex = device->CreateTexture(dsDesc);
				RHIRenderTargetSetDesc dsTargetDesc;
				dsTargetDesc.HasDepth = true;
				dsTargetDesc.Depth = { dsTex, 0, -1, -1 };
				auto dsTargets = dsTex != nullptr ? device->CreateRenderTargetSet(dsTargetDesc) : nullptr;
				if (dsTargets != nullptr)
				{
					device->BeginFrame();
					cmd->BeginRenderTargets(dsTargets, ClearMode::COLOR_DEPTH_STENCIL, Color(0, 0, 0, 1));
					cmd->EndRenderTargets();
					device->EndFrame();
				}
				RHIPixelData dsRead;
				ds24 = dsTargets != nullptr && !device->Readback(dsTex, dsRead);
			}
		}
		webgpu::WaitForQueue(context);
		valid = valid && !webgpu::HasErrors(context);
		valid = valid && compressed && mrtClear && mrtKeep && colorDepth && depthOnly && layerSelect && cubeSelect
			&& sliceSelect && copy3d && copyCube && copyMismatch && ds24;
		std::cout << "webgpu-resource-smoke: rgb=" << (rgbRead.Pixels.size() == 12)
			<< " mips=" << green(mipRead2) << " array=" << green(arrayRead) << " volume=" << green(volumeRead)
			<< " dynamic=" << (bufferRead.Bytes.size() == 4 * sizeof(uint32_t)) << " bc1_odd=" << compressed
			<< " mrt=" << mrtClear << " mrt_keep=" << mrtKeep
			<< " color_depth=" << colorDepth << " depth_only=" << depthOnly
			<< " layer=" << layerSelect << " cube=" << cubeSelect << " slice3d=" << sliceSelect
			<< " copy3d=" << copy3d << " copycube=" << copyCube << " copy_mismatch=" << copyMismatch
			<< " ds24=" << ds24
			<< " validation_errors=" << (webgpu::HasErrors(context) ? 1 : 0) << (valid ? " PASS\n" : " FAIL\n");
		if (webgpu::HasErrors(context)) std::cerr << webgpu::ErrorText(context) << "\n";
		RHI::DestroyDevice();
		return valid ? 0 : 1;
	}
}
