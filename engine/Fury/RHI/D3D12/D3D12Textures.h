#ifndef _FURY_D3D12_TEXTURES_H_
#define _FURY_D3D12_TEXTURES_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <wrl/client.h>

#include "Fury/RHI/RHIDevice.h"

namespace fury
{
	class RHID3D12Device;

	class FURY_API D3D12Texture final : public RHITexture
	{
	public:
		static std::shared_ptr<D3D12Texture> Create(RHID3D12Device *device, const RHITextureDesc &desc);
		~D3D12Texture() override;

		const RHITextureDesc &GetDesc() const override { return m_Desc; }
		uintptr_t GetNativeHandle() const override { return reinterpret_cast<uintptr_t>(m_Resource.Get()); }
		ID3D12Resource *Get() const { return m_Resource.Get(); }
		unsigned int GetMipCount() const { return m_MipCount; }
		unsigned int GetLayerCount() const { return m_LayerCount; }
		unsigned int GetSubresourceCount() const { return static_cast<unsigned int>(m_States.size()); }
		uint32_t GetSubresourceIndex(int mipLevel, int layer = 0, int plane = 0) const;
		D3D12_RESOURCE_STATES GetState(uint32_t subresource) const;
		void Transition(ID3D12GraphicsCommandList *commands, uint32_t subresource, D3D12_RESOURCE_STATES state);
		void TransitionAll(ID3D12GraphicsCommandList *commands, D3D12_RESOURCE_STATES state);
		void UavBarrier(ID3D12GraphicsCommandList *commands, uint32_t subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES);
		D3D12_CPU_DESCRIPTOR_HANDLE GetShaderResourceView(int mipLevel = -1, int layer = -1);
		D3D12_CPU_DESCRIPTOR_HANDLE GetSamplerDescriptor() const { return m_SamplerHandle; }
		void ApplySampler(const RHISamplerDesc &sampler);
		bool Upload(const void *data, size_t size, int mipLevel, int layer);
		bool UploadLevels(const RHITextureLevelUpload *levels, size_t count);
		void UploadFloat32(const float *data, size_t componentCount, int mipLevel, int layer);

	private:
		struct ViewEntry
		{
			int MipLevel = -1;
			int Layer = -1;
			Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> Heap;
			D3D12_CPU_DESCRIPTOR_HANDLE Handle = {};
		};

		bool CreateWholeView();
		D3D12_CPU_DESCRIPTOR_HANDLE CreateView(int mipLevel, int layer);

		RHID3D12Device *m_Device = nullptr;
		RHITextureDesc m_Desc;
		Microsoft::WRL::ComPtr<ID3D12Resource> m_Resource;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_SrvHeap;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_SamplerHeap;
		std::vector<ViewEntry> m_Views;
		std::vector<D3D12_RESOURCE_STATES> m_States;
		D3D12_CPU_DESCRIPTOR_HANDLE m_SamplerHandle = {};
		unsigned int m_MipCount = 0;
		unsigned int m_LayerCount = 0;
	};

	using D3D12TextureRef = std::shared_ptr<D3D12Texture>;
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_TEXTURES_H_
