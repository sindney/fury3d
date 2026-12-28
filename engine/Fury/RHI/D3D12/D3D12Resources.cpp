#include "Fury/RHI/D3D12/D3D12Resources.h"

#if FURY_RHI_D3D12

#include "Fury/Log.h"
#include "Fury/RHI/D3D12/D3D12EnumMap.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace fury
{
	namespace
	{
		D3D12_RESOURCE_DESC BufferDesc(size_t size, D3D12_RESOURCE_FLAGS flags)
		{
			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = static_cast<UINT64>(std::max<size_t>(size, 1));
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.SampleDesc.Count = 1;
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			desc.Flags = flags;
			return desc;
		}

		std::wstring Widen(const std::string &text)
		{
			if (text.empty()) return L"Fury.D3D12.Buffer";
			const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			if (length <= 0) return L"Fury.D3D12.Buffer";
			std::wstring out(static_cast<size_t>(length), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
			return out;
		}

		Microsoft::WRL::ComPtr<ID3D12Resource> CreateUpload(ID3D12Device *device,
			const void *data, size_t size)
		{
			D3D12_HEAP_PROPERTIES heap = {};
			heap.Type = D3D12_HEAP_TYPE_UPLOAD;
			const D3D12_RESOURCE_DESC desc = BufferDesc(size, D3D12_RESOURCE_FLAG_NONE);
			Microsoft::WRL::ComPtr<ID3D12Resource> upload;
			const HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload));
			if (FAILED(hr))
			{
				FURYE << "D3D12 buffer upload allocation failed with 0x" << std::hex
					<< static_cast<unsigned int>(hr) << std::dec;
				return nullptr;
			}
			D3D12_RANGE readRange = { 0, 0 };
			void *mapped = nullptr;
			if (FAILED(upload->Map(0, &readRange, &mapped)) || mapped == nullptr)
			{
				FURYE << "D3D12 buffer upload mapping failed";
				return nullptr;
			}
			std::memcpy(mapped, data, size);
			upload->Unmap(0, nullptr);
			upload->SetName(L"Fury.D3D12.BufferUpload");
			return upload;
		}

		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> CreateBufferViewHeap(ID3D12Device *device)
		{
			D3D12_DESCRIPTOR_HEAP_DESC desc = {};
			desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
			desc.NumDescriptors = 1;
			desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
			Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
			return SUCCEEDED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap))) ? heap : nullptr;
		}

		void RecordTransition(ID3D12GraphicsCommandList *commands, ID3D12Resource *resource,
			D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
		{
			if (before == after) return;
			D3D12_RESOURCE_BARRIER barrier = {};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = resource;
			barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			barrier.Transition.StateBefore = before;
			barrier.Transition.StateAfter = after;
			commands->ResourceBarrier(1, &barrier);
		}
	}

	bool D3D12Buffer::Allocate(size_t capacity, D3D12_RESOURCE_STATES initialState)
	{
		if (m_Desc.Type == RHIBufferType::UNIFORM)
		{
			if (capacity > std::numeric_limits<size_t>::max() - D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT + 1)
				return false;
			capacity = (std::max<size_t>(capacity, 1) + D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT - 1)
				& ~(static_cast<size_t>(D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT) - 1);
		}
		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = D3D12_HEAP_TYPE_DEFAULT;
		const D3D12_RESOURCE_DESC nativeDesc = BufferDesc(capacity, D3D12EnumMap::BufferResourceFlags(m_Desc));
		Microsoft::WRL::ComPtr<ID3D12Resource> resource;
		const HRESULT hr = m_Device->GetNativeDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
			&nativeDesc, initialState, nullptr, IID_PPV_ARGS(&resource));
		if (FAILED(hr))
		{
			FURYE << "D3D12Buffer: allocation failed for '" << m_Desc.Name << "' with 0x" << std::hex
				<< static_cast<unsigned int>(hr) << std::dec;
			return false;
		}
		const std::wstring name = Widen(m_Desc.Name);
		resource->SetName(name.c_str());
		m_Resource = resource;
		m_State = initialState;
		m_Capacity = static_cast<size_t>(nativeDesc.Width);
		return true;
	}

	std::shared_ptr<D3D12Buffer> D3D12Buffer::Create(RHID3D12Device *device,
		const RHIBufferDesc &desc, const void *initialData)
	{
		if (device == nullptr || device->GetNativeDevice() == nullptr) return nullptr;
		auto out = std::shared_ptr<D3D12Buffer>(new D3D12Buffer());
		out->m_Device = device;
		out->m_Desc = desc;
		const bool upload = initialData != nullptr && desc.Size > 0;
		if (!out->Allocate(desc.Size, upload ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12EnumMap::BufferState(desc)))
			return nullptr;
		if (!upload) return out;

		auto staging = CreateUpload(device->GetNativeDevice(), initialData, desc.Size);
		if (!staging) return nullptr;
		const D3D12_RESOURCE_STATES finalState = D3D12EnumMap::BufferState(desc);
		ID3D12Resource *resource = out->m_Resource.Get();
		const bool recorded = device->RecordResourceCommands(
			[resource, staging, finalState, size = desc.Size](ID3D12GraphicsCommandList *commands) {
				commands->CopyBufferRegion(resource, 0, staging.Get(), 0, size);
				RecordTransition(commands, resource, D3D12_RESOURCE_STATE_COPY_DEST, finalState);
			});
		if (!recorded)
		{
			device->RetireNativeResourceForFrame(staging.Get());
			return nullptr;
		}
		out->m_State = finalState;
		device->RetireNativeResourceForFrame(staging.Get());
		return out;
	}

	D3D12Buffer::~D3D12Buffer()
	{
		if (m_Device == nullptr) return;
		if (m_Resource) m_Device->RetireNativeResourceForFrame(m_Resource.Get());
		for (const auto &view : m_Views)
			if (view.Heap) m_Device->RetireNativeResourceForFrame(view.Heap.Get());
	}

	D3D12_GPU_VIRTUAL_ADDRESS D3D12Buffer::GetGPUVirtualAddress() const
	{
		return m_Resource ? m_Resource->GetGPUVirtualAddress() : 0;
	}

	D3D12_VERTEX_BUFFER_VIEW D3D12Buffer::GetVertexBufferView() const
	{
		D3D12_VERTEX_BUFFER_VIEW view = {};
		if (!m_Resource) return view;
		view.BufferLocation = GetGPUVirtualAddress();
		view.SizeInBytes = static_cast<UINT>(std::min<size_t>(m_Desc.Size, std::numeric_limits<UINT>::max()));
		view.StrideInBytes = m_Desc.Stride;
		return view;
	}

	D3D12_INDEX_BUFFER_VIEW D3D12Buffer::GetIndexBufferView() const
	{
		D3D12_INDEX_BUFFER_VIEW view = {};
		if (!m_Resource) return view;
		view.BufferLocation = GetGPUVirtualAddress();
		view.SizeInBytes = static_cast<UINT>(std::min<size_t>(m_Desc.Size, std::numeric_limits<UINT>::max()));
		view.Format = D3D12EnumMap::IndexFormat(m_Desc.Index32);
		return view;
	}

	void D3D12Buffer::RetireViews(ID3D12Resource *resource)
	{
		for (auto it = m_Views.begin(); it != m_Views.end();)
		{
			if (it->Resource != resource)
			{
				++it;
				continue;
			}
			if (it->Heap) m_Device->RetireNativeResourceForFrame(it->Heap.Get());
			it = m_Views.erase(it);
		}
	}

	D3D12_CPU_DESCRIPTOR_HANDLE D3D12Buffer::GetView(BufferViewType type, bool raw)
	{
		if (!m_Resource || m_Desc.Size == 0) return {};
		for (const auto &entry : m_Views)
			if (entry.Type == type && entry.Resource == m_Resource.Get() && entry.Raw == raw
				&& entry.Size == m_Desc.Size && entry.Stride == m_Desc.Stride)
				return entry.Heap->GetCPUDescriptorHandleForHeapStart();

		BufferViewEntry entry;
		entry.Type = type;
		entry.Resource = m_Resource.Get();
		entry.Raw = raw;
		entry.Size = m_Desc.Size;
		entry.Stride = m_Desc.Stride;
		entry.Heap = CreateBufferViewHeap(m_Device->GetNativeDevice());
		if (!entry.Heap) return {};
		const D3D12_CPU_DESCRIPTOR_HANDLE handle = entry.Heap->GetCPUDescriptorHandleForHeapStart();
		if (type == BufferViewType::Constant)
		{
			D3D12_CONSTANT_BUFFER_VIEW_DESC view = {};
			view.BufferLocation = GetGPUVirtualAddress();
			view.SizeInBytes = static_cast<UINT>(std::min<size_t>(m_Capacity, std::numeric_limits<UINT>::max()));
			m_Device->GetNativeDevice()->CreateConstantBufferView(&view, handle);
		}
		else
		{
			const UINT elements = static_cast<UINT>(raw ? m_Desc.Size / 4
				: m_Desc.Size / (m_Desc.Stride > 0 ? m_Desc.Stride : 4));
			if (elements == 0) return {};
			if (type == BufferViewType::ShaderResource)
			{
				D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
				view.Format = raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
				view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
				view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
				view.Buffer.NumElements = elements;
				view.Buffer.StructureByteStride = raw ? 0 : (m_Desc.Stride > 0 ? m_Desc.Stride : 4);
				view.Buffer.Flags = raw ? D3D12_BUFFER_SRV_FLAG_RAW : D3D12_BUFFER_SRV_FLAG_NONE;
				m_Device->GetNativeDevice()->CreateShaderResourceView(m_Resource.Get(), &view, handle);
			}
			else
			{
				D3D12_UNORDERED_ACCESS_VIEW_DESC view = {};
				view.Format = raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
				view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
				view.Buffer.NumElements = elements;
				view.Buffer.StructureByteStride = raw ? 0 : (m_Desc.Stride > 0 ? m_Desc.Stride : 4);
				view.Buffer.Flags = raw ? D3D12_BUFFER_UAV_FLAG_RAW : D3D12_BUFFER_UAV_FLAG_NONE;
				m_Device->GetNativeDevice()->CreateUnorderedAccessView(m_Resource.Get(), nullptr, &view, handle);
			}
		}
		m_Views.push_back(std::move(entry));
		return handle;
	}

	D3D12_CPU_DESCRIPTOR_HANDLE D3D12Buffer::GetConstantBufferView()
	{
		return GetView(BufferViewType::Constant, false);
	}

	D3D12_CPU_DESCRIPTOR_HANDLE D3D12Buffer::GetShaderResourceView(bool raw)
	{
		return GetView(BufferViewType::ShaderResource, raw);
	}

	D3D12_CPU_DESCRIPTOR_HANDLE D3D12Buffer::GetUnorderedAccessView(bool raw)
	{
		return GetView(BufferViewType::UnorderedAccess, raw);
	}

	void D3D12Buffer::Transition(ID3D12GraphicsCommandList *commands, D3D12_RESOURCE_STATES state)
	{
		if (commands == nullptr || !m_Resource || m_State == state) return;
		RecordTransition(commands, m_Resource.Get(), m_State, state);
		m_State = state;
	}

	void D3D12Buffer::UavBarrier(ID3D12GraphicsCommandList *commands)
	{
		if (commands == nullptr || !m_Resource) return;
		D3D12_RESOURCE_BARRIER barrier = {};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
		barrier.UAV.pResource = m_Resource.Get();
		commands->ResourceBarrier(1, &barrier);
	}

	void D3D12Buffer::Update(const void *data, size_t size, size_t offset)
	{
		if (m_Device == nullptr || !m_Resource || data == nullptr || size == 0
			|| offset > std::numeric_limits<size_t>::max() - size)
			return;

		const size_t needed = offset + size;
		const size_t nextSize = std::max(m_Desc.Size, needed);
		auto staging = CreateUpload(m_Device->GetNativeDevice(), data, size);
		if (!staging) return;

		auto previous = m_Resource;
		const size_t previousCapacity = m_Capacity;
		const size_t previousSize = m_Desc.Size;
		const D3D12_RESOURCE_STATES previousState = m_State;
		const bool preserve = previousSize > 0 && !(offset == 0 && size >= previousSize);
		RetireViews(previous.Get());
		if (!Allocate(nextSize, D3D12_RESOURCE_STATE_COPY_DEST)) return;

		auto replacement = m_Resource;
		const bool recorded = m_Device->RecordResourceCommands(
			[previous, replacement, staging, previousState, previousSize, preserve, offset, size](
				ID3D12GraphicsCommandList *commands) {
				if (preserve)
				{
					RecordTransition(commands, previous.Get(), previousState, D3D12_RESOURCE_STATE_COPY_SOURCE);
					commands->CopyBufferRegion(replacement.Get(), 0, previous.Get(), 0, previousSize);
				}
				commands->CopyBufferRegion(replacement.Get(), offset, staging.Get(), 0, size);
				if (preserve) RecordTransition(commands, previous.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, previousState);
				RecordTransition(commands, replacement.Get(), D3D12_RESOURCE_STATE_COPY_DEST, previousState);
			});
		if (!recorded)
		{
			m_Resource = previous;
			m_Capacity = previousCapacity;
			m_State = previousState;
			m_Device->RetireNativeResourceForFrame(replacement.Get());
			m_Device->RetireNativeResourceForFrame(staging.Get());
			return;
		}

		m_State = previousState;
		m_Desc.Size = nextSize;
		m_Device->RetireNativeResourceForFrame(previous.Get());
		m_Device->RetireNativeResourceForFrame(staging.Get());
	}
}

#endif // FURY_RHI_D3D12
