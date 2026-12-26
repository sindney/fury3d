#ifndef _FURY_D3D12_RENDER_TARGETS_H_
#define _FURY_D3D12_RENDER_TARGETS_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include "Fury/RHI/D3D12/D3D12Textures.h"

namespace fury
{
	class FURY_API D3D12RenderTargetSet final : public RHIRenderTargetSet
	{
	public:
		struct AttachmentState
		{
			D3D12TextureRef Texture;
			int MipLevel = 0;
			int Layer = -1;
			int CubeFace = -1;
		};

		static std::shared_ptr<D3D12RenderTargetSet> Create(RHID3D12Device *device,
			const RHIRenderTargetSetDesc &desc);
		~D3D12RenderTargetSet() override;

		int GetWidth() const override { return m_Width; }
		int GetHeight() const override { return m_Height; }
		unsigned int GetColorCount() const override { return static_cast<unsigned int>(m_Colors.size()); }
		RHITextureRef GetColorTexture(unsigned int index) const override;
		RHITextureRef GetDepthTexture() const override;
		uintptr_t GetNativeHandle() const override { return 0; }
		void SetAttachmentLayer(unsigned int index, int layer) override;
		void SetAttachmentCubeFace(unsigned int index, int face) override;

		const AttachmentState &GetColorState(unsigned int index) const { return m_Colors[index]; }
		const AttachmentState &GetDepthState() const { return m_Depth; }
		bool HasDepth() const { return m_HasDepth; }
		bool IsAttachmentLayered(unsigned int index) const;
		unsigned int GetAttachmentLayerCount(unsigned int index) const;
		D3D12_CPU_DESCRIPTOR_HANDLE GetAttachmentView(unsigned int index);
		uint32_t GetAttachmentSubresource(unsigned int index) const;
		static void ResolveSlice(const AttachmentState &state, TextureType type,
			unsigned int &mipLevel, unsigned int &slice);

	private:
		struct ViewEntry
		{
			const void *Texture = nullptr;
			int MipLevel = 0;
			int Layer = -1;
			int CubeFace = -1;
			Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> Heap;
			D3D12_CPU_DESCRIPTOR_HANDLE Handle = {};
		};

		RHID3D12Device *m_Device = nullptr;
		std::vector<AttachmentState> m_Colors;
		AttachmentState m_Depth;
		std::vector<ViewEntry> m_Views;
		int m_Width = 0;
		int m_Height = 0;
		bool m_HasDepth = false;
	};

	using D3D12RenderTargetSetRef = std::shared_ptr<D3D12RenderTargetSet>;
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_RENDER_TARGETS_H_
