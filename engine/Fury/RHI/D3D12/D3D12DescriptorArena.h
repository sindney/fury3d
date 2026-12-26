#ifndef _FURY_D3D12_DESCRIPTOR_ARENA_H_
#define _FURY_D3D12_DESCRIPTOR_ARENA_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <wrl/client.h>

#include <vector>

namespace fury
{
	class RHID3D12Device;

	struct D3D12DescriptorAllocation
	{
		D3D12_CPU_DESCRIPTOR_HANDLE Cpu = {};
		D3D12_GPU_DESCRIPTOR_HANDLE Gpu = {};
		uint32_t Offset = 0;
		explicit operator bool() const { return Cpu.ptr != 0 && Gpu.ptr != 0; }
	};

	class FURY_API D3D12DescriptorArena final
	{
	public:
		D3D12DescriptorArena(RHID3D12Device *device, D3D12_DESCRIPTOR_HEAP_TYPE type,
			uint32_t pageCapacity, uint32_t maxPages);
		~D3D12DescriptorArena();

		D3D12DescriptorAllocation Allocate(uint32_t count);
		void Reset();
		ID3D12DescriptorHeap *GetCurrentHeap() const;
		uint32_t GetPageCount() const { return static_cast<uint32_t>(m_Pages.size()); }
		uint32_t GetAllocatedCount() const { return m_AllocatedCount; }
		uint32_t GetExhaustionCount() const { return m_ExhaustionCount; }
		uint32_t GetPeakAllocatedCount() const { return m_PeakAllocatedCount; }

	private:
		struct Page
		{
			Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> Heap;
			D3D12_CPU_DESCRIPTOR_HANDLE CpuStart = {};
			D3D12_GPU_DESCRIPTOR_HANDLE GpuStart = {};
		};

		bool AddPage();

		RHID3D12Device *m_Device = nullptr;
		D3D12_DESCRIPTOR_HEAP_TYPE m_Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		std::vector<Page> m_Pages;
		uint32_t m_PageCapacity = 0;
		uint32_t m_MaxPages = 0;
		uint32_t m_Stride = 0;
		uint32_t m_PageIndex = 0;
		uint32_t m_Offset = 0;
		uint32_t m_AllocatedCount = 0;
		uint32_t m_PeakAllocatedCount = 0;
		uint32_t m_ExhaustionCount = 0;
		bool m_Exhausted = false;
	};
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_DESCRIPTOR_ARENA_H_
