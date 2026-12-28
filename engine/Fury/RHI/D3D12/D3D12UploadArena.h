#ifndef _FURY_D3D12_UPLOAD_ARENA_H_
#define _FURY_D3D12_UPLOAD_ARENA_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <wrl/client.h>

#include <vector>

namespace fury
{
	class RHID3D12Device;

	struct D3D12UploadAllocation
	{
		void *Cpu = nullptr;
		D3D12_GPU_VIRTUAL_ADDRESS Gpu = 0;
		uint64_t Offset = 0;
		explicit operator bool() const { return Cpu != nullptr && Gpu != 0; }
	};

	class FURY_API D3D12UploadArena final
	{
	public:
		D3D12UploadArena(RHID3D12Device *device, uint64_t pageBytes, uint32_t maxPages);
		~D3D12UploadArena();

		D3D12UploadAllocation Allocate(uint64_t size, uint64_t alignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
		void Reset();
		uint32_t GetPageCount() const { return static_cast<uint32_t>(m_Pages.size()); }
		uint32_t GetExhaustionCount() const { return m_ExhaustionCount; }
		uint64_t GetPeakBytes() const { return m_PeakBytes; }

	private:
		struct Page
		{
			Microsoft::WRL::ComPtr<ID3D12Resource> Resource;
			unsigned char *Mapped = nullptr;
			D3D12_GPU_VIRTUAL_ADDRESS Gpu = 0;
		};

		bool AddPage();

		RHID3D12Device *m_Device = nullptr;
		std::vector<Page> m_Pages;
		uint64_t m_PageBytes = 0;
		uint32_t m_MaxPages = 0;
		uint32_t m_PageIndex = 0;
		uint64_t m_Offset = 0;
		uint64_t m_PeakBytes = 0;
		uint32_t m_ExhaustionCount = 0;
		bool m_Exhausted = false;
	};
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_UPLOAD_ARENA_H_
