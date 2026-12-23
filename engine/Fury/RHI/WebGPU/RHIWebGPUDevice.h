#ifndef _FURY_RHI_WEBGPU_DEVICE_H_
#define _FURY_RHI_WEBGPU_DEVICE_H_

#include "Fury/RHI/RHIDevice.h"
#include "Fury/RHI/WebGPU/WgpuCompat.h"

namespace fury
{
	class PlatformWindow;
	class WebGPUCommandList;

	class RHIWebGPUDevice final : public RHIDevice
	{
	public:
		RHIWebGPUDevice();
		bool Initialize(const RHIWindowInfo& window, std::string& error);
#if PLATFORM_EMSCRIPTEN
		void InitializeAsync(const RHIWindowInfo& window, std::function<void(bool, const std::string&)> callback);
#endif
		~RHIWebGPUDevice() override;

		RHIBackend GetBackend() const override { return RHIBackend::WEBGPU; }
		const RHICapabilities& GetCapabilities() const override { return m_Caps; }
		void SetBackbufferSize(WindowSize size) override;
		RHITextureRef CreateTexture(const RHITextureDesc& desc) override;
		void UpdateTexture(const RHITextureRef& texture, const void* data, size_t size, int mipLevel, int layer) override;
		void UpdateTextureFloat32(const RHITextureRef& texture, const float* data, size_t componentCount, int mipLevel, int layer) override;
		void GenerateMipmaps(const RHITextureRef& texture) override;
		void UpdateSampler(const RHITextureRef& texture, const RHISamplerDesc& sampler) override;
		RHIBufferRef CreateBuffer(const RHIBufferDesc& desc, const void* initialData) override;
		void UpdateBuffer(const RHIBufferRef& buffer, const void* data, size_t size, size_t offset) override;
		RHIIndirectBatchRef CreateIndirectBatch(const RHIIndirectBatchDesc& desc) override;
		bool ReadbackBuffer(const RHIBufferReadbackRequest& request, RHIBufferReadbackResult& result) override;
		std::uint64_t RequestReadback(const RHIReadbackRequest& request) override;
		bool TakeReadbackResult(std::uint64_t id, RHIReadbackResult& result) override;
		RHIShaderModuleRef CreateShaderModule(const std::string& name, const RHIShaderBlob& vertex,
			const RHIShaderBlob& fragment, const RHIShaderBlob& geometry) override;
		RHIShaderModuleRef CreateComputeModule(const std::string& name, const RHIShaderBlob& compute) override;
		RHIGraphicsPipelineRef CreateGraphicsPipeline(const RHIGraphicsPipelineDesc& desc,
			const RHIShaderModuleRef& shaders) override;
		RHIRenderTargetSetRef CreateRenderTargetSet(const RHIRenderTargetSetDesc& desc) override;
		RHICommandList* GetCommandList() override;
		void BeginFrame() override;
		void EndFrame() override;
		void Present() override;
		bool Readback(const RHITextureRef& texture, RHIPixelData& out) override;
		bool ReadbackBackbuffer(RHIPixelData& out) override;
		bool ReadbackPixelUInt(const RHITextureRef& texture, int x, int y, unsigned int& out) override;
		void RetireDeletedResources() override;

		webgpu::WgpuContext& GetContext() { return m_Context; }
		bool ProbeActiveDevice(int width, int height);

	private:
		bool FinishInitialize();

		webgpu::WgpuContext m_Context;
		std::unique_ptr<WebGPUCommandList> m_CommandList;
		RHICapabilities m_Caps;
	};

	int RunWebGPUDeviceSmoke(PlatformWindow& window);
	int RunWebGPUShaderSmoke(PlatformWindow& window);
	int RunWebGPUResourceSmoke(PlatformWindow& window);
	int RunWebGPUDrawSmoke(PlatformWindow& window);
}

#endif
