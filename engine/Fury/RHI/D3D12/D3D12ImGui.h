#ifndef _FURY_D3D12_IMGUI_H_
#define _FURY_D3D12_IMGUI_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <wrl/client.h>

#include "Fury/RHI/D3D12/D3D12Textures.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

struct ImGui_ImplDX12_InitInfo;

namespace fury
{
	class RHID3D12Device;

	class D3D12ImGui final
	{
	public:
		explicit D3D12ImGui(RHID3D12Device *device);
		~D3D12ImGui();

		bool Initialize();
		void Shutdown();
		void WarmUpFontAtlas();
		void Draw(void *drawData);
		uintptr_t GetTextureId(const RHITextureRef &texture);
		void TrackTexture(const RHITextureRef &texture);
		void RetireTextures();

	private:
		struct TextureEntry
		{
			const D3D12Texture *Key = nullptr;
			std::weak_ptr<D3D12Texture> Texture;
		};

		static void AllocateDescriptor(ImGui_ImplDX12_InitInfo *info,
			D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpu);
		static void FreeDescriptor(ImGui_ImplDX12_InitInfo *info,
			D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE gpu);
		uint32_t AllocateDescriptorLocked();
		void RegisterTextureLocked(const D3D12TextureRef &texture);
		void RetireDrawTextures(void *drawData);

		RHID3D12Device *m_Device = nullptr;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_Heap;
		D3D12_CPU_DESCRIPTOR_HANDLE m_CpuStart = {};
		D3D12_GPU_DESCRIPTOR_HANDLE m_GpuStart = {};
		uint32_t m_Stride = 0;
		std::vector<uint32_t> m_FreeDescriptors;
		std::vector<std::weak_ptr<D3D12Texture>> m_TrackedTextures;
		std::unordered_map<const D3D12Texture *, uint32_t> m_TextureDescriptors;
		std::unordered_map<uint32_t, TextureEntry> m_Textures;
		std::mutex m_Mutex;
		std::atomic<bool> m_Ready{ false };
		bool m_Initialized = false;
	};
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_IMGUI_H_
