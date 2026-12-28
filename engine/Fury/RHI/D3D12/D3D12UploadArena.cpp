#include "Fury/RHI/D3D12/D3D12UploadArena.h"

#if FURY_RHI_D3D12

#include "Fury/RHI/D3D12/D3D12Stats.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"

#include <algorithm>

namespace fury
{
	D3D12UploadArena::D3D12UploadArena(RHID3D12Device *device, uint64_t pageBytes, uint32_t maxPages)
		: m_Device(device), m_PageBytes(pageBytes), m_MaxPages(maxPages)
	{
	}

	D3D12UploadArena::~D3D12UploadArena()
	{
		if (D3D12Stats::Enabled())
			std::cerr << "D3D12 stats upload arena=" << this << " peakBytes=" << m_PeakBytes
				<< " pages=" << m_Pages.size() << " reservedBytes=" << m_Pages.size() * m_PageBytes
				<< " exhaustions=" << m_ExhaustionCount << std::endl;
		if (m_Device == nullptr) return;
		for (auto &page : m_Pages)
		{
			if (page.Resource)
			{
				page.Resource->Unmap(0, nullptr);
				m_Device->RetireNativeResourceForFrame(page.Resource.Get());
			}
		}
	}

	bool D3D12UploadArena::AddPage()
	{
		if (m_Device == nullptr || m_Pages.size() >= m_MaxPages) return false;
		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = D3D12_HEAP_TYPE_UPLOAD;
		D3D12_RESOURCE_DESC desc = {};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = m_PageBytes;
		desc.Height = 1;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		Page page;
		if (FAILED(m_Device->GetNativeDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
			&desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&page.Resource))))
			return false;
		D3D12_RANGE readRange = { 0, 0 };
		if (FAILED(page.Resource->Map(0, &readRange, reinterpret_cast<void **>(&page.Mapped))) || !page.Mapped)
			return false;
		page.Gpu = page.Resource->GetGPUVirtualAddress();
		m_Pages.push_back(std::move(page));
		return true;
	}

	D3D12UploadAllocation D3D12UploadArena::Allocate(uint64_t size, uint64_t alignment)
	{
		if (size == 0 || size > m_PageBytes || alignment == 0) return {};
		if (m_Exhausted)
		{
			++m_ExhaustionCount;
			return {};
		}
		const uint64_t alignedOffset = (m_Offset + alignment - 1) & ~(alignment - 1);
		if (m_Pages.empty() && !AddPage()) return {};
		if (alignedOffset > m_PageBytes || size > m_PageBytes - alignedOffset)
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
		const uint64_t offset = (m_Offset + alignment - 1) & ~(alignment - 1);
		Page &page = m_Pages[m_PageIndex];
		D3D12UploadAllocation out;
		out.Cpu = page.Mapped + offset;
		out.Gpu = page.Gpu + offset;
		out.Offset = offset;
		m_Offset = offset + size;
		m_PeakBytes = std::max(m_PeakBytes, m_PageIndex * m_PageBytes + m_Offset);
		return out;
	}

	void D3D12UploadArena::Reset()
	{
		m_PageIndex = 0;
		m_Offset = 0;
		m_Exhausted = false;
	}
}

#endif // FURY_RHI_D3D12
