#ifndef _FURY_RHI_WEBGPU_RENDER_TARGETS_H_
#define _FURY_RHI_WEBGPU_RENDER_TARGETS_H_

#include <vector>

#include "Fury/RHI/WebGPU/WebGPUResources.h"

namespace fury
{
	class WebGPURenderTargetSet final : public RHIRenderTargetSet
	{
	public:
		struct Attachment
		{
			RHITextureRef Texture;
			int MipLevel = 0;
			int Layer = -1;
			int CubeFace = -1;
			WGPUTextureView View = nullptr;
		};

		WebGPURenderTargetSet(webgpu::WgpuContext& context, const RHIRenderTargetSetDesc& desc);
		~WebGPURenderTargetSet() override;

		int GetWidth() const override { return m_Width; }
		int GetHeight() const override { return m_Height; }
		unsigned int GetColorCount() const override { return static_cast<unsigned int>(m_Colors.size()); }
		RHITextureRef GetColorTexture(unsigned int index) const override;
		RHITextureRef GetDepthTexture() const override;
		void SetAttachmentLayer(unsigned int index, int layer) override;
		void SetAttachmentCubeFace(unsigned int index, int face) override;
		uintptr_t GetNativeHandle() const override;
		const std::vector<Attachment>& GetColors() const { return m_Colors; }
		const Attachment& GetDepth() const { return m_Depth; }
		bool HasDepth() const { return m_HasDepth; }

	private:
		void Refresh(Attachment& attachment);

		webgpu::WgpuContext* m_Context;
		std::vector<Attachment> m_Colors;
		Attachment m_Depth;
		bool m_HasDepth = false;
		int m_Width = 0;
		int m_Height = 0;
	};

	std::shared_ptr<WebGPURenderTargetSet> CreateRenderTargetSet(webgpu::WgpuContext& context,
		const RHIRenderTargetSetDesc& desc);
	bool CopyTexture(webgpu::WgpuContext& context, WebGPUTexture& source, WebGPUTexture& destination);
}

#endif
