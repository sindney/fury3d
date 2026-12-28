#include "Fury/RHI/D3D12/D3D12DescriptorArena.h"

#if FURY_RHI_D3D12

#include "Fury/RHI/D3D12/D3D12Stats.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"

#include <algorithm>

namespace fury
{
	D3D12DescriptorArena::D3D12DescriptorArena(RHID3D12Device *device, D3D12_DESCRIPTOR_HEAP_TYPE type,
		uint32_t pageCapacity, uint32_t maxPages)
		: m_Device(device), m_Type(type), m_PageCapacity(pageCapacity), m_MaxPages(maxPages)
	{
		if (m_Device != nullptr)
			m_Stride = m_Device->GetNativeDevice()->GetDescriptorHandleIncrementSize(type);
	}

	D3D12DescriptorArena::~D3D12DescriptorArena()
	{
		if (D3D12Stats::Enabled())
			std::cerr << "D3D12 stats descriptor arena=" << this << " type=" << m_Type
				<< " peakDescriptors=" << m_PeakAllocatedCount << " pages=" << m_Pages.size()
				<< " reservedDescriptors=" << m_Pages.size() * static_cast<size_t>(m_PageCapacity)
				<< " exhaustions=" << m_ExhaustionCount << std::endl;
		if (m_Device == nullptr) return;
		for (auto &page : m_Pages)
			if (page.Heap) m_Device->RetireNativeResourceForFrame(page.Heap.Get());
	}

	bool D3D12DescriptorArena::AddPage()
	{
		if (m_Device == nullptr || m_Pages.size() >= m_MaxPages) return false;
		D3D12_DESCRIPTOR_HEAP_DESC desc = {};
		desc.Type = m_Type;
		desc.NumDescriptors = m_PageCapacity;
		desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		Page page;
		if (FAILED(m_Device->GetNativeDevice()->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&page.Heap))))
			return false;
		page.CpuStart = page.Heap->GetCPUDescriptorHandleForHeapStart();
		page.GpuStart = page.Heap->GetGPUDescriptorHandleForHeapStart();
		m_Pages.push_back(std::move(page));
		return true;
	}

	D3D12DescriptorAllocation D3D12DescriptorArena::Allocate(uint32_t count)
	{
		if (count == 0 || count > m_PageCapacity || m_Stride == 0) return {};
		if (m_Exhausted)
		{
			++m_ExhaustionCount;
			return {};
		}
		if (m_Pages.empty() && !AddPage()) return {};
		if (m_Offset > m_PageCapacity || count > m_PageCapacity - m_Offset)
		{
			++m_PageIndex;
			m_Offset = 0;
			if (m_PageIndex >= m_Pages.size() && (m_PageIndex >= m_MaxPages || !AddPage()))
			{
				m_Exhausted = true;
				++m_ExhaustionCount;
				return {};
			}
		}
		const Page &page = m_Pages[m_PageIndex];
		D3D12DescriptorAllocation out;
		out.Cpu.ptr = page.CpuStart.ptr + static_cast<SIZE_T>(m_Offset) * m_Stride;
		out.Gpu.ptr = page.GpuStart.ptr + static_cast<UINT64>(m_Offset) * m_Stride;
		out.Offset = m_Offset;
		m_Offset += count;
		m_AllocatedCount += count;
		m_PeakAllocatedCount = std::max(m_PeakAllocatedCount, m_AllocatedCount);
		return out;
	}

	void D3D12DescriptorArena::Reset()
	{
		m_PageIndex = 0;
		m_Offset = 0;
		m_AllocatedCount = 0;
		m_Exhausted = false;
	}

	ID3D12DescriptorHeap *D3D12DescriptorArena::GetCurrentHeap() const
	{
		return m_Pages.empty() || m_Exhausted ? nullptr : m_Pages[m_PageIndex].Heap.Get();
	}
}

#endif // FURY_RHI_D3D12
