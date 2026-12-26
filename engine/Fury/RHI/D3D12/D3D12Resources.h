#ifndef _FURY_D3D12_RESOURCES_H_
#define _FURY_D3D12_RESOURCES_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <wrl/client.h>

#include <vector>

#include "Fury/RHI/RHIResources.h"

namespace fury
{
	class RHID3D12Device;

	class FURY_API D3D12Buffer final : public RHIBuffer
	{
	public:
		static std::shared_ptr<D3D12Buffer> Create(RHID3D12Device *device,
			const RHIBufferDesc &desc, const void *initialData);
		~D3D12Buffer() override;

		const RHIBufferDesc &GetDesc() const override { return m_Desc; }
		uintptr_t GetNativeHandle() const override { return reinterpret_cast<uintptr_t>(m_Resource.Get()); }
		ID3D12Resource *Get() const { return m_Resource.Get(); }
		D3D12_GPU_VIRTUAL_ADDRESS GetGPUVirtualAddress() const;
		D3D12_VERTEX_BUFFER_VIEW GetVertexBufferView() const;
		D3D12_INDEX_BUFFER_VIEW GetIndexBufferView() const;
		D3D12_CPU_DESCRIPTOR_HANDLE GetConstantBufferView();
		D3D12_CPU_DESCRIPTOR_HANDLE GetShaderResourceView(bool raw = false);
		D3D12_CPU_DESCRIPTOR_HANDLE GetUnorderedAccessView(bool raw = false);
		D3D12_RESOURCE_STATES GetState() const { return m_State; }
		size_t GetCapacity() const { return m_Capacity; }
		void Transition(ID3D12GraphicsCommandList *commands, D3D12_RESOURCE_STATES state);
		void UavBarrier(ID3D12GraphicsCommandList *commands);
		void Update(const void *data, size_t size, size_t offset);

	private:
		enum class BufferViewType { Constant, ShaderResource, UnorderedAccess };

		struct BufferViewEntry
		{
			BufferViewType Type = BufferViewType::Constant;
			Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> Heap;
			ID3D12Resource *Resource = nullptr;
			bool Raw = false;
			size_t Size = 0;
			size_t Stride = 0;
		};

		bool Allocate(size_t capacity, D3D12_RESOURCE_STATES initialState);
		D3D12_CPU_DESCRIPTOR_HANDLE GetView(BufferViewType type, bool raw);
		void RetireViews(ID3D12Resource *resource);

		RHID3D12Device *m_Device = nullptr;
		RHIBufferDesc m_Desc;
		Microsoft::WRL::ComPtr<ID3D12Resource> m_Resource;
		std::vector<BufferViewEntry> m_Views;
		D3D12_RESOURCE_STATES m_State = D3D12_RESOURCE_STATE_COMMON;
		size_t m_Capacity = 0;
	};

	using D3D12BufferRef = std::shared_ptr<D3D12Buffer>;
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_RESOURCES_H_
