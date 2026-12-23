#ifndef _FURY_RHI_WEBGPU_RESOURCES_H_
#define _FURY_RHI_WEBGPU_RESOURCES_H_

#include "Fury/RHI/RHIResources.h"
#include "Fury/RHI/WebGPU/WgpuCompat.h"

namespace fury
{
	class WebGPUTexture final : public RHITexture
	{
	public:
		WebGPUTexture(webgpu::WgpuContext& context, const RHITextureDesc& desc,
			WGPUTexture texture, WGPUTextureView view, WGPUSampler sampler);
		~WebGPUTexture() override;

		const RHITextureDesc& GetDesc() const override { return m_Desc; }
		uintptr_t GetNativeHandle() const override { return reinterpret_cast<uintptr_t>(m_Texture); }
		WGPUTexture Get() const { return m_Texture; }
		WGPUTextureView GetView() const { return m_View; }
		WGPUSampler GetSampler() const { return m_Sampler; }
		WGPUSampler GetNonFilteringSampler();
		WGPUTextureView CreateView(int mipLevel = -1, int layer = -1) const;
		void UpdateSampler(const RHISamplerDesc& sampler);

	private:
		webgpu::WgpuContext* m_Context;
		RHITextureDesc m_Desc;
		WGPUTexture m_Texture = nullptr;
		WGPUTextureView m_View = nullptr;
		WGPUSampler m_Sampler = nullptr;
		WGPUSampler m_NonFilteringSampler = nullptr;
	};

	class WebGPUBuffer final : public RHIBuffer
	{
	public:
		WebGPUBuffer(webgpu::WgpuContext& context, const RHIBufferDesc& desc, WGPUBuffer buffer);
		~WebGPUBuffer() override;

		const RHIBufferDesc& GetDesc() const override { return m_Desc; }
		uintptr_t GetNativeHandle() const override { return reinterpret_cast<uintptr_t>(m_Buffer); }
		WGPUBuffer Get() const { return m_Buffer; }
		void Replace(WGPUBuffer buffer, size_t size);

	private:
		webgpu::WgpuContext* m_Context;
		RHIBufferDesc m_Desc;
		WGPUBuffer m_Buffer = nullptr;
	};

	WGPUSampler CreateSampler(webgpu::WgpuContext& context, const RHISamplerDesc& desc, bool depthTexture = false);
	std::shared_ptr<WebGPUTexture> CreateTexture(webgpu::WgpuContext& context, const RHITextureDesc& desc);
	std::shared_ptr<WebGPUBuffer> CreateBuffer(webgpu::WgpuContext& context, const RHIBufferDesc& desc,
		const void* initialData);
	void UpdateBuffer(webgpu::WgpuContext& context, WebGPUBuffer& buffer, const void* data, size_t size, size_t offset);
	void UpdateTexture(webgpu::WgpuContext& context, WebGPUTexture& texture, const void* data, size_t size,
		int mipLevel, int layer);
	void UpdateTextureFloat32(webgpu::WgpuContext& context, WebGPUTexture& texture, const float* data,
		size_t componentCount, int mipLevel, int layer);
	bool ReadbackTexture(webgpu::WgpuContext& context, WebGPUTexture& texture, RHIPixelData& out, int mipLevel = 0);
	bool ReadbackBackbuffer(webgpu::WgpuContext& context, RHIPixelData& out);
	bool ReadbackBuffer(webgpu::WgpuContext& context, const RHIBufferReadbackRequest& request,
		RHIBufferReadbackResult& result);
	std::uint64_t RequestReadback(webgpu::WgpuContext& context, const RHIReadbackRequest& request);
	bool TakeReadbackResult(webgpu::WgpuContext& context, std::uint64_t id, RHIReadbackResult& result);
	void CancelReadbacks(webgpu::WgpuContext& context);
	bool GenerateMipmaps(webgpu::WgpuContext& context, WebGPUTexture& texture);
}

#endif
