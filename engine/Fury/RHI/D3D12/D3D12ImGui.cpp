#include "Fury/RHI/D3D12/D3D12ImGui.h"

#if FURY_RHI_D3D12

#include "ImGui/imgui.h"
#include "ImGui/backends/imgui_impl_dx12.h"

#include "Fury/Log.h"
#include "Fury/RHI/D3D12/D3D12CommandList.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"

#include <algorithm>
#include <unordered_set>

namespace fury
{
	namespace
	{
		constexpr uint32_t kDescriptorCapacity = 1024;
	}

	D3D12ImGui::D3D12ImGui(RHID3D12Device *device)
		: m_Device(device)
	{
	}

	D3D12ImGui::~D3D12ImGui()
	{
		Shutdown();
	}

	void D3D12ImGui::AllocateDescriptor(ImGui_ImplDX12_InitInfo *info,
		D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpu)
	{
		auto *self = static_cast<D3D12ImGui *>(info->UserData);
		std::lock_guard<std::mutex> lock(self->m_Mutex);
		const uint32_t index = self->AllocateDescriptorLocked();
		if (index == UINT32_MAX)
		{
			cpu->ptr = 0;
			gpu->ptr = 0;
			FURYE << "D3D12 ImGui descriptor heap exhausted";
			return;
		}
		cpu->ptr = self->m_CpuStart.ptr + static_cast<SIZE_T>(index) * self->m_Stride;
		gpu->ptr = self->m_GpuStart.ptr + static_cast<UINT64>(index) * self->m_Stride;
	}

	void D3D12ImGui::FreeDescriptor(ImGui_ImplDX12_InitInfo *info,
		D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE gpu)
	{
		(void)gpu;
		auto *self = static_cast<D3D12ImGui *>(info->UserData);
		if (self->m_Heap == nullptr || cpu.ptr < self->m_CpuStart.ptr || self->m_Stride == 0)
			return;
		const SIZE_T offset = cpu.ptr - self->m_CpuStart.ptr;
		if (offset % self->m_Stride != 0) return;
		const uint32_t index = static_cast<uint32_t>(offset / self->m_Stride);
		if (index >= kDescriptorCapacity) return;
		self->m_Device->RetireCallbackForFrame([self, index]() {
			std::lock_guard<std::mutex> lock(self->m_Mutex);
			if (self->m_Ready) self->m_FreeDescriptors.push_back(index);
		});
	}

	uint32_t D3D12ImGui::AllocateDescriptorLocked()
	{
		if (m_FreeDescriptors.empty()) return UINT32_MAX;
		const uint32_t index = m_FreeDescriptors.back();
		m_FreeDescriptors.pop_back();
		return index;
	}

	bool D3D12ImGui::Initialize()
	{
		if (m_Ready || m_Device == nullptr || ImGui::GetCurrentContext() == nullptr
			|| m_Device->GetBackbufferFormat() == DXGI_FORMAT_UNKNOWN)
			return false;

		D3D12_DESCRIPTOR_HEAP_DESC heapDesc = {};
		heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		heapDesc.NumDescriptors = kDescriptorCapacity;
		heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		if (FAILED(m_Device->GetNativeDevice()->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_Heap))))
		{
			FURYE << "D3D12 ImGui descriptor heap creation failed";
			return false;
		}
		m_Heap->SetName(L"Fury.D3D12.ImGui.Descriptors");
		m_CpuStart = m_Heap->GetCPUDescriptorHandleForHeapStart();
		m_GpuStart = m_Heap->GetGPUDescriptorHandleForHeapStart();
		m_Stride = m_Device->GetNativeDevice()->GetDescriptorHandleIncrementSize(heapDesc.Type);
		m_FreeDescriptors.resize(kDescriptorCapacity);
		for (uint32_t i = 0; i < kDescriptorCapacity; ++i)
			m_FreeDescriptors[i] = kDescriptorCapacity - 1 - i;

		ImGui_ImplDX12_InitInfo info;
		info.Device = m_Device->GetNativeDevice();
		info.CommandQueue = m_Device->GetNativeQueue();
		info.NumFramesInFlight = static_cast<int>(m_Device->GetSwapchainBufferCount());
		info.RTVFormat = m_Device->GetBackbufferFormat();
		info.DSVFormat = DXGI_FORMAT_UNKNOWN;
		info.UserData = this;
		info.SrvDescriptorHeap = m_Heap.Get();
		info.SrvDescriptorAllocFn = &D3D12ImGui::AllocateDescriptor;
		info.SrvDescriptorFreeFn = &D3D12ImGui::FreeDescriptor;
		if (!ImGui_ImplDX12_Init(&info))
		{
			FURYE << "D3D12 ImGui backend initialization failed";
			Shutdown();
			return false;
		}
		m_Initialized = true;
		if (!ImGui_ImplDX12_CreateDeviceObjects())
		{
			FURYE << "D3D12 ImGui device object creation failed";
			Shutdown();
			return false;
		}

		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Ready = true;
			for (auto &weak : m_TrackedTextures)
				if (auto texture = weak.lock()) RegisterTextureLocked(texture);
		}
		return true;
	}

	void D3D12ImGui::RegisterTextureLocked(const D3D12TextureRef &texture)
	{
		if (texture == nullptr || m_TextureDescriptors.count(texture.get()) != 0) return;
		const D3D12_CPU_DESCRIPTOR_HANDLE source = texture->GetShaderResourceView();
		if (source.ptr == 0) return;
		const uint32_t index = AllocateDescriptorLocked();
		if (index == UINT32_MAX)
		{
			FURYE << "D3D12 ImGui texture descriptor heap exhausted";
			return;
		}
		D3D12_CPU_DESCRIPTOR_HANDLE destination = m_CpuStart;
		destination.ptr += static_cast<SIZE_T>(index) * m_Stride;
		m_Device->GetNativeDevice()->CopyDescriptorsSimple(1, destination, source,
			D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		m_TextureDescriptors[texture.get()] = index;
		m_Textures[index] = { texture.get(), texture };
	}

	void D3D12ImGui::TrackTexture(const RHITextureRef &texture)
	{
		auto native = std::static_pointer_cast<D3D12Texture>(texture);
		if (native == nullptr) return;
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (m_Ready) RegisterTextureLocked(native);
		else m_TrackedTextures.push_back(native);
	}

	uintptr_t D3D12ImGui::GetTextureId(const RHITextureRef &texture)
	{
		auto native = std::static_pointer_cast<D3D12Texture>(texture);
		if (native == nullptr || !m_Ready) return 0;
		std::lock_guard<std::mutex> lock(m_Mutex);
		auto found = m_TextureDescriptors.find(native.get());
		if (found == m_TextureDescriptors.end())
		{
			RegisterTextureLocked(native);
			found = m_TextureDescriptors.find(native.get());
		}
		if (found == m_TextureDescriptors.end()) return 0;
		return static_cast<uintptr_t>(m_GpuStart.ptr
			+ static_cast<UINT64>(found->second) * m_Stride);
	}

	void D3D12ImGui::RetireTextures()
	{
		if (!m_Ready) return;
		std::vector<uint32_t> expired;
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			for (auto it = m_Textures.begin(); it != m_Textures.end();)
			{
				if (!it->second.Texture.expired())
				{
					++it;
					continue;
				}
				m_TextureDescriptors.erase(it->second.Key);
				expired.push_back(it->first);
				it = m_Textures.erase(it);
			}
			m_TrackedTextures.erase(std::remove_if(m_TrackedTextures.begin(), m_TrackedTextures.end(),
				[](const auto &texture) { return texture.expired(); }), m_TrackedTextures.end());
		}
		for (uint32_t index : expired)
			m_Device->RetireCallbackForFrame([this, index]() {
				std::lock_guard<std::mutex> lock(m_Mutex);
				if (m_Ready) m_FreeDescriptors.push_back(index);
			});
	}

	void D3D12ImGui::RetireDrawTextures(void *drawData)
	{
		auto *data = static_cast<ImDrawData *>(drawData);
		std::unordered_set<uint32_t> used;
		std::vector<D3D12TextureRef> textures;
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			for (const ImDrawList *list : data->CmdLists)
				for (const ImDrawCmd &command : list->CmdBuffer)
				{
					const UINT64 id = static_cast<UINT64>(command.GetTexID());
					if (id < m_GpuStart.ptr || m_Stride == 0) continue;
					const UINT64 offset = id - m_GpuStart.ptr;
					if (offset % m_Stride != 0) continue;
					const uint32_t index = static_cast<uint32_t>(offset / m_Stride);
					if (!used.insert(index).second) continue;
					auto found = m_Textures.find(index);
					if (found != m_Textures.end())
						if (auto texture = found->second.Texture.lock()) textures.push_back(std::move(texture));
				}
		}
		for (const auto &texture : textures) m_Device->RetainResourceForFrame(texture);
	}

	void D3D12ImGui::WarmUpFontAtlas()
	{
		if (!m_Ready || ImGui::GetCurrentContext() == nullptr) return;
		for (ImTextureData *texture : ImGui::GetIO().Fonts->TexList)
			if (texture->Status != ImTextureStatus_OK) ImGui_ImplDX12_UpdateTexture(texture);
	}

	void D3D12ImGui::Draw(void *drawData)
	{
		auto *data = static_cast<ImDrawData *>(drawData);
		if (!m_Ready || data == nullptr || ImGui::GetCurrentContext() == nullptr
			|| m_Device->GetNativeCommandList() == nullptr)
			return;
		auto *commands = static_cast<D3D12CommandList *>(m_Device->GetCommandList());
		if (commands == nullptr) return;
		RetireDrawTextures(data);
		commands->SetSRGBWriteEnabled(false);
		commands->BeginBackbuffer(m_Device->GetBackbufferWidth(), m_Device->GetBackbufferHeight(),
			ClearMode::NONE, Color(0, 0, 0, 1));
		ID3D12GraphicsCommandList *native = m_Device->GetNativeCommandList();
		const D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_Device->GetBackbufferRtv(true);
		native->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
		ID3D12DescriptorHeap *heap = m_Heap.Get();
		native->SetDescriptorHeaps(1, &heap);
		ImGui_ImplDX12_NewFrame();
		ImGui_ImplDX12_RenderDrawData(data, native);
		commands->EndRenderTargets();
		commands->SetSRGBWriteEnabled(true);
	}

	void D3D12ImGui::Shutdown()
	{
		if (m_Device == nullptr || (!m_Initialized && m_Heap == nullptr)) return;
		std::string error;
		if (!m_Device->WaitForGpu(error)) FURYE << error;
		m_Ready = false;
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Textures.clear();
			m_TextureDescriptors.clear();
			m_TrackedTextures.clear();
			m_FreeDescriptors.clear();
		}
		if (m_Initialized && ImGui::GetCurrentContext() != nullptr)
			ImGui_ImplDX12_Shutdown();
		m_Initialized = false;
		m_Device->RetireDeletedResources();
		m_Heap.Reset();
		m_CpuStart = {};
		m_GpuStart = {};
		m_Stride = 0;
	}
}

#endif // FURY_RHI_D3D12
