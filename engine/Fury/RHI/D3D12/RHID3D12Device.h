#ifndef _FURY_RHI_D3D12_DEVICE_H_
#define _FURY_RHI_D3D12_DEVICE_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <dxgi1_6.h>
#include <dxgidebug.h>
#include <wrl/client.h>

#include "Fury/RHI/D3D12/D3D12DescriptorArena.h"
#include "Fury/RHI/D3D12/D3D12MipGeneration.h"
#include "Fury/RHI/D3D12/D3D12Textures.h"
#include "Fury/RHI/D3D12/D3D12UploadArena.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace fury
{
	class D3D12ImGui;
	class D3D12IndirectContext;

	struct D3D12FeatureSnapshot
	{
		uint32_t shaderModel = 0;		bool int64ShaderOps = false;
		bool atomicInt64OnTypedResource = false;
		bool atomicInt64OnDescriptorHeapResource = false;
		uint32_t resourceBindingTier = 0;
		uint32_t resourceHeapTier = 0;
		uint32_t maxTextureSize = 0;
		uint32_t maxTextureArrayLayers = 0;
		uint32_t maxStorageBufferRange = 0;
		bool supportsBC = false;
	};

	class FURY_API RHID3D12Device final : public RHIDevice
	{
	public:
		~RHID3D12Device() override;

		RHIBackend GetBackend() const override { return RHIBackend::D3D12; }
		const RHICapabilities &GetCapabilities() const override { return m_Caps; }
		void SetClusteredLightingSupported(bool supported) override { m_Caps.SupportsClusteredLighting = supported; }

		ID3D12Device *GetNativeDevice() const { return m_Device.Get(); }
		ID3D12CommandQueue *GetNativeQueue() const { return m_Queue.Get(); }
		IDXGISwapChain3 *GetSwapchain() const { return m_Swapchain.Get(); }
		ID3D12GraphicsCommandList *GetNativeCommandList() { return m_FrameContexts[m_FrameContextIndex].CommandList.Get(); }
		bool RecordResourceCommands(const std::function<void(ID3D12GraphicsCommandList *commands)> &record);
		ID3D12Fence *GetFrameFence() const { return m_Fence.Get(); }
		uint32_t GetCurrentFrameContextIndex() const { return m_FrameContextIndex; }
		bool IsFrameActive() const { return m_FrameActive; }
		uint32_t GetInFlightFrameCount() const { return m_InFlightFrames; }
		uint32_t GetMaxInFlightFrameCount() const { return m_MaxInFlightFrames; }
		uint64_t GetSubmittedFrameCount() const { return m_SubmittedFrames; }
		uint64_t GetBeginFrameWaitCount() const { return m_BeginFrameWaitCount; }
		uint64_t GetDrainWaitCount() const { return m_DrainWaitCount; }
		uint64_t GetFrameContextFenceValue(uint32_t index) const { return index < 3 ? m_FrameContexts[index].FenceValue : 0; }
		uint64_t GetFrameContextResetFenceValue(uint32_t index) const { return index < 3 ? m_FrameContexts[index].ResetFenceValue : 0; }
		ID3D12Resource *GetBackbuffer() const { return m_Backbuffers[m_CurrentBackbufferIndex].Get(); }
		ID3D12Resource *GetLastPresentedBackbuffer() const { return m_Backbuffers[m_LastPresentedIndex].Get(); }
		D3D12_CPU_DESCRIPTOR_HANDLE GetBackbufferRtv(bool unorm) const;
		DXGI_FORMAT GetBackbufferFormat() const { return m_BackbufferFormat; }
		DXGI_FORMAT GetBackbufferSrgbFormat() const { return m_BackbufferSrgbFormat; }
		uint32_t GetSwapchainBufferCount() const { return 3; }
		uint32_t GetBackbufferWidth() const { return m_BackbufferWidth; }
		uint32_t GetBackbufferHeight() const { return m_BackbufferHeight; }
		bool WaitForGpu(std::string &error);
		bool HasDeviceFailed() const
		{
			return m_DeviceFailed || m_SwapchainFailed
				|| (m_Device && FAILED(m_Device->GetDeviceRemovedReason()));
		}
		void RetireNativeResourceForFrame(IUnknown *resource);
		void RetireCallbackForFrame(std::function<void()> release);
		void RetainResourceForFrame(const std::shared_ptr<const void> &resource) override;
		uint32_t GetPendingRetirementCount() const { return static_cast<uint32_t>(m_Retirements.size()); }
		uint64_t GetPendingRetirementFenceValue(uint32_t index) const
		{
			return index < m_Retirements.size() ? m_Retirements[index].FenceValue : 0;
		}
		uint64_t GetRetiredResourceCount() const { return m_RetiredResources; }
		const D3D12FeatureSnapshot &GetD3D12Features() const { return m_Features; }
		D3D12DescriptorArena *GetResourceDescriptorArena();
		D3D12DescriptorArena *GetSamplerDescriptorArena();
		D3D12UploadArena *GetUploadArena();
		D3D12TextureRef GetFallbackTexture(TextureType type);
		D3D12MipGenerator *GetMipGenerator();
		D3D12IndirectContext *GetIndirectContext();
		const std::string &GetAdapterName() const { return m_AdapterName; }
		bool CheckDeviceRemoved(const char *operation, std::string &error);
		size_t GetValidationErrorCount() const;
		std::vector<std::string> GetValidationMessages() const;

		RHITextureRef CreateTexture(const RHITextureDesc &desc) override;
		void UpdateTexture(const RHITextureRef &texture, const void *data, size_t size, int mipLevel = 0, int layer = -1) override;
		bool UpdateTextureLevels(const RHITextureRef &texture, const RHITextureLevelUpload *levels, size_t count) override;
		void UpdateTextureFloat32(const RHITextureRef &texture, const float *data, size_t componentCount, int mipLevel = 0, int layer = -1) override;
		void GenerateMipmaps(const RHITextureRef &texture) override;
		void UpdateSampler(const RHITextureRef &texture, const RHISamplerDesc &sampler) override;
		RHIBufferRef CreateBuffer(const RHIBufferDesc &desc, const void *initialData = nullptr) override;
		void UpdateBuffer(const RHIBufferRef &buffer, const void *data, size_t size, size_t offset = 0) override;
		RHIIndirectBatchRef CreateIndirectBatch(const RHIIndirectBatchDesc &desc) override;
		bool ReadbackBuffer(const RHIBufferReadbackRequest &request, RHIBufferReadbackResult &out) override;
		RHIShaderModuleRef CreateShaderModule(const std::string &name, const RHIShaderBlob &vertex,
			const RHIShaderBlob &fragment, const RHIShaderBlob &geometry) override;
		RHIShaderModuleRef CreateComputeModule(const std::string &name, const RHIShaderBlob &compute) override;
		RHIGraphicsPipelineRef CreateGraphicsPipeline(const RHIGraphicsPipelineDesc &desc, const RHIShaderModuleRef &shaders) override;
		RHIRenderTargetSetRef CreateRenderTargetSet(const RHIRenderTargetSetDesc &desc) override;
		RHICommandList *GetCommandList() override;
		bool InitUiRenderer() override;
		void ShutdownUiRenderer() override;
		void DrawUiOverlay(void *drawData) override;
		uintptr_t GetUiTextureId(const RHITextureRef &texture) override;
		void WarmUpUiFontAtlas() override;
		void SetBackbufferSize(WindowSize size) override;
		void BeginFrame() override;
		void EndFrame() override;
		void Present() override;
		bool Readback(const RHITextureRef &texture, RHIPixelData &out) override;
		bool ReadbackBackbuffer(RHIPixelData &out) override;
		bool ReadbackPixelUInt(const RHITextureRef &texture, int x, int y, unsigned int &out) override;
		void RetireDeletedResources() override;

	private:
		RHID3D12Device();
		friend RHIDevice *CreateD3D12Device(const RHIWindowInfo &window);

		struct D3D12Retirement
		{
			uint64_t FenceValue = 0;
			Microsoft::WRL::ComPtr<IUnknown> NativeResource;
			std::shared_ptr<const void> SharedResource;
			std::function<void()> Release;
		};

		struct D3D12FrameContext
		{
			Microsoft::WRL::ComPtr<ID3D12CommandAllocator> Allocator;
			Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> CommandList;
			std::unique_ptr<D3D12DescriptorArena> ResourceDescriptors;
			std::unique_ptr<D3D12DescriptorArena> SamplerDescriptors;
			std::unique_ptr<D3D12UploadArena> Uploads;
			uint64_t FenceValue = 0;
			uint64_t ResetFenceValue = 0;
			bool InFlight = false;
		};

		bool Initialize(const RHIWindowInfo &window, std::string &error);
		bool QueryFeatures(std::string &error);
		bool CreateSwapchain(const RHIWindowInfo &window, std::string &error);
		bool CreateBackbufferViews(std::string &error);
		bool EnsureReadbackCapacity(uint64_t size, std::string &error);
		bool ResetReadbackCommands(std::string &error);
		bool SubmitReadbackCommands(std::string &error);
		bool SplitFrameForReadback(std::string &error);
		bool ResumeFrameAfterReadback(std::string &error);
		class ReadbackFrameScope;
		void RetireCompletedFrames();
		bool WaitForFrameContext(uint32_t index, std::string &error);
		bool CheckHr(HRESULT hr, const char *operation, std::string &error) const;
		void AppendDredContext(std::string &error) const;
		void AppendDxgiDiagnostics(std::string &error) const;
		void RecordShaderLoad(const std::string &name, int source, uint64_t microseconds);
		void LogStats() const;
		static void WINAPI MessageCallback(D3D12_MESSAGE_CATEGORY category, D3D12_MESSAGE_SEVERITY severity,
			D3D12_MESSAGE_ID id, LPCSTR description, void *context);

		Microsoft::WRL::ComPtr<IDXGIFactory6> m_Factory;
		Microsoft::WRL::ComPtr<IDXGIAdapter1> m_Adapter;
		Microsoft::WRL::ComPtr<ID3D12Device> m_Device;
		Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_Queue;
		Microsoft::WRL::ComPtr<ID3D12InfoQueue1> m_InfoQueue;
		Microsoft::WRL::ComPtr<IDXGIInfoQueue> m_DxgiInfoQueue;
		std::vector<D3D12Retirement> m_Retirements;
		std::set<std::shared_ptr<const void>, std::owner_less<std::shared_ptr<const void>>> m_FrameRetainedResources;
		uint32_t m_PeakPendingRetirements = 0;
		uint64_t m_ShaderBlobLoads = 0;
		uint64_t m_ShaderDdcHits = 0;
		uint64_t m_ShaderCompiles = 0;
		uint64_t m_ShaderBlobMicroseconds = 0;
		uint64_t m_ShaderDdcHitMicroseconds = 0;
		uint64_t m_ShaderCompileMicroseconds = 0;
		std::unique_ptr<D3D12MipGenerator> m_MipGenerator;
		D3D12IndirectContext *m_IndirectContext = nullptr;
		D3D12ImGui *m_UiRenderer = nullptr;
		std::shared_ptr<RHICommandList> m_CommandList;
		uint64_t m_RetiredResources = 0;
		Microsoft::WRL::ComPtr<IDXGISwapChain3> m_Swapchain;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_RtvHeap;
		Microsoft::WRL::ComPtr<ID3D12Resource> m_Backbuffers[3];
		D3D12FrameContext m_FrameContexts[3];
		Microsoft::WRL::ComPtr<ID3D12CommandAllocator> m_ReadbackAllocator;
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_ReadbackCommandList;
		Microsoft::WRL::ComPtr<ID3D12Resource> m_ReadbackBuffer;
		uint64_t m_ReadbackCapacity = 0;
		Microsoft::WRL::ComPtr<ID3D12Fence> m_Fence;
		HANDLE m_FenceEvent = nullptr;
		uint64_t m_FenceValue = 0;
		D3D12_RESOURCE_STATES m_BackbufferStates[3] = {
			D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PRESENT };
		DXGI_FORMAT m_BackbufferFormat = DXGI_FORMAT_UNKNOWN;
		DXGI_FORMAT m_BackbufferSrgbFormat = DXGI_FORMAT_UNKNOWN;
		uint32_t m_BackbufferWidth = 0;
		uint32_t m_BackbufferHeight = 0;
		uint32_t m_CurrentBackbufferIndex = 0;
		uint32_t m_LastPresentedIndex = 0;
		uint32_t m_FrameContextIndex = 0;
		uint32_t m_InFlightFrames = 0;
		uint32_t m_MaxInFlightFrames = 0;
		uint64_t m_SubmittedFrames = 0;
		uint64_t m_BeginFrameWaitCount = 0;
		uint64_t m_DrainWaitCount = 0;
		uint32_t m_RtvStride = 0;
		bool m_Vsync = true;
		bool m_FrameActive = false;
		bool m_DeviceFailed = false;
		bool m_SwapchainFailed = false;
		DWORD m_CallbackCookie = 0;
		bool m_CallbackRegistered = false;
		mutable std::mutex m_ValidationMutex;
		std::vector<std::string> m_ValidationMessages;
		size_t m_ValidationErrorCount = 0;
		RHICapabilities m_Caps;
		D3D12FeatureSnapshot m_Features;
		std::string m_AdapterName;
		D3D12TextureRef m_FallbackTextures[5];
	};
}

#endif // FURY_RHI_D3D12

#endif // _FURY_RHI_D3D12_DEVICE_H_
