#include "Fury/RHI/D3D12/RHID3D12Device.h"

#if FURY_RHI_D3D12

#ifndef FURY_D3D12_SHADER_CACHE
#define FURY_D3D12_SHADER_CACHE 0
#endif
#ifndef FURY_D3D12_COMMANDS
#define FURY_D3D12_COMMANDS FURY_D3D12_SHADER_CACHE
#endif

#include "Fury/Log.h"
#include "Fury/RHI/D3D12/D3D12EnumMap.h"
#include "Fury/RHI/D3D12/D3D12MipGeneration.h"
#include "Fury/RHI/D3D12/D3D12RenderTargets.h"
#include "Fury/RHI/D3D12/D3D12Resources.h"
#include "Fury/RHI/D3D12/D3D12Stats.h"
#include "Fury/RHI/D3D12/D3D12Textures.h"

#if FURY_D3D12_SHADER_CACHE
#include "Fury/RHI/D3D12/D3D12ShaderModules.h"
#include "Fury/RHI/D3D12/D3D12Pipelines.h"
#include "Fury/ShaderCache.h"
#endif
#if FURY_D3D12_COMMANDS
#include "Fury/RHI/D3D12/D3D12CommandList.h"
#include "Fury/RHI/D3D12/D3D12ImGui.h"
#include "Fury/RHI/D3D12/D3D12Indirect.h"
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <set>

namespace fury
{
	namespace
	{
		std::atomic<RHID3D12Device *> g_LiveD3D12Device{ nullptr };

		std::string Narrow(const wchar_t *text)
		{
			if (!text) return "";
			const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
			if (length <= 1) return "";
			std::string out(static_cast<size_t>(length), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), length, nullptr, nullptr);
			out.resize(static_cast<size_t>(length - 1));
			for (char &c : out)
				if (c == '\r' || c == '\n') c = ' ';
			return out;
		}

		std::string HresultText(HRESULT hr)
		{
			char text[16];
			snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned int>(hr));
			return text;
		}

		void RecordResourceTransition(ID3D12GraphicsCommandList *commands, ID3D12Resource *resource,
			uint32_t subresource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
		{
			if (before == after) return;
			D3D12_RESOURCE_BARRIER barrier = {};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = resource;
			barrier.Transition.Subresource = subresource;
			barrier.Transition.StateBefore = before;
			barrier.Transition.StateAfter = after;
			commands->ResourceBarrier(1, &barrier);
		}

		unsigned int ChannelCount(TextureFormat format)
		{
			switch (format)
			{
			case TextureFormat::R8: case TextureFormat::R16: case TextureFormat::R16F:
			case TextureFormat::R32F: case TextureFormat::R32UI:
			case TextureFormat::DEPTH16: case TextureFormat::DEPTH24: case TextureFormat::DEPTH32F:
			case TextureFormat::DEPTH32F_STENCIL8: case TextureFormat::DEPTH24_STENCIL8:
				return 1;
			case TextureFormat::RG8: case TextureFormat::RG16: case TextureFormat::RG16F:
			case TextureFormat::RG32F:
				return 2;
			case TextureFormat::RGB8: case TextureFormat::RGB16: case TextureFormat::RGB16F:
			case TextureFormat::RGB32F: case TextureFormat::SRGB: case TextureFormat::SRGB8:
				return 3;
			case TextureFormat::RGBA8: case TextureFormat::RGBA16: case TextureFormat::RGBA16F:
			case TextureFormat::RGBA32F: case TextureFormat::SRGB_ALPHA: case TextureFormat::SRGB8_ALPHA8:
				return 4;
			default:
				return 0;
			}
		}

		bool IsFloatTexture(TextureFormat format)
		{
			switch (format)
			{
			case TextureFormat::R16F: case TextureFormat::R32F:
			case TextureFormat::RG16F: case TextureFormat::RG32F:
			case TextureFormat::RGB16F: case TextureFormat::RGB32F:
			case TextureFormat::RGBA16F: case TextureFormat::RGBA32F:
			case TextureFormat::DEPTH24: case TextureFormat::DEPTH32F:
			case TextureFormat::DEPTH32F_STENCIL8:
				return true;
			default:
				return false;
			}
		}

		bool IsHalfTexture(TextureFormat format)
		{
			return format == TextureFormat::R16F || format == TextureFormat::RG16F
				|| format == TextureFormat::RGB16F || format == TextureFormat::RGBA16F;
		}

		float HalfToFloat(unsigned short value)
		{
			const unsigned int sign = value & 0x8000u;
			const unsigned int exponent = (value >> 10) & 0x1Fu;
			const unsigned int mantissa = value & 0x3FFu;
			const float result = exponent == 0 ? mantissa / 16777216.0f
				: std::ldexp(1.0f + mantissa / 1024.0f, static_cast<int>(exponent) - 15);
			return sign ? -result : result;
		}

		unsigned char To8(float value)
		{
			return static_cast<unsigned char>(std::max(0.0f, std::min(1.0f, value)) * 255.0f);
		}
	}

	RHID3D12Device::RHID3D12Device()
	{
		g_LiveD3D12Device.store(this, std::memory_order_release);
	}

	RHID3D12Device::~RHID3D12Device()
	{
		g_LiveD3D12Device.store(nullptr, std::memory_order_release);
		LogStats();
		if (m_FrameActive) EndFrame();
		if (m_Device && m_Queue && SUCCEEDED(m_Device->GetDeviceRemovedReason()))
		{
			std::string error;
			(void)WaitForGpu(error);
		}
#if FURY_D3D12_COMMANDS
		delete m_UiRenderer;
		m_UiRenderer = nullptr;
#endif
		if (m_InfoQueue && m_CallbackRegistered)
			m_InfoQueue->UnregisterMessageCallback(m_CallbackCookie);
		m_CommandList.reset();
		m_FrameRenderTargets.clear();
#if FURY_D3D12_COMMANDS
		delete m_IndirectContext;
		m_IndirectContext = nullptr;
#endif
		if (m_FenceEvent) CloseHandle(m_FenceEvent);
	}

	void RHID3D12Device::RecordShaderLoad(const std::string &name, int source, uint64_t microseconds)
	{
		if (source == 1)
		{
			++m_ShaderDdcHits;
			m_ShaderDdcHitMicroseconds += microseconds;
		}
		else if (source == 2)
		{
			++m_ShaderCompiles;
			m_ShaderCompileMicroseconds += microseconds;
		}
		else
		{
			++m_ShaderBlobLoads;
			m_ShaderBlobMicroseconds += microseconds;
		}
		if (D3D12Stats::Enabled())
			std::cerr << "D3D12 stats shader name=" << name << " source="
				<< (source == 1 ? "ddc" : (source == 2 ? "compiled" : "blob"))
				<< " loadUs=" << microseconds << std::endl;
	}

	void RHID3D12Device::LogStats() const
	{
		if (!D3D12Stats::Enabled()) return;
		std::cerr << "D3D12 stats shader blobLoads=" << m_ShaderBlobLoads << " blobUs=" << m_ShaderBlobMicroseconds
			<< " ddcHits=" << m_ShaderDdcHits << " ddcUs=" << m_ShaderDdcHitMicroseconds
			<< " compiles=" << m_ShaderCompiles << " compileUs=" << m_ShaderCompileMicroseconds << std::endl;
		std::cerr << "D3D12 stats peakPendingRetirements=" << m_PeakPendingRetirements
			<< " maxInFlightFrames=" << m_MaxInFlightFrames << " retiredResources=" << m_RetiredResources
			<< " submittedFrames=" << m_SubmittedFrames << " drainWaits=" << m_DrainWaitCount << std::endl;
#if FURY_D3D12_SHADER_CACHE
		D3D12RootSignatureCache::DefaultCache()->LogStats();
#endif
	}

	bool RHID3D12Device::CheckHr(HRESULT hr, const char *operation, std::string &error) const
	{
		if (SUCCEEDED(hr)) return true;
		error = std::string(operation) + " failed with " + HresultText(hr);
		AppendDxgiDiagnostics(error);
		return false;
	}

	void RHID3D12Device::AppendDredContext(std::string &error) const
	{
		if (!m_Device) return;
		Microsoft::WRL::ComPtr<ID3D12DeviceRemovedExtendedData> dred;
		if (FAILED(m_Device->QueryInterface(IID_PPV_ARGS(&dred))) || !dred) return;
		D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT breadcrumbs = {};
		if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput(&breadcrumbs)))
		{
			uint32_t count = 0;
			for (const D3D12_AUTO_BREADCRUMB_NODE *node = breadcrumbs.pHeadAutoBreadcrumbNode;
				node && count < 8; node = node->pNext, ++count)
			{
				error += "; breadcrumb";
				if (node->BreadcrumbCount > 0 && node->pCommandHistory)
					error += " op=" + std::to_string(node->pCommandHistory[node->BreadcrumbCount - 1]);
				else if (node->pLastBreadcrumbValue)
					error += " op=" + std::to_string(*node->pLastBreadcrumbValue);
				if (node->pCommandListDebugNameW) error += " list=" + Narrow(node->pCommandListDebugNameW);
				if (node->pCommandQueueDebugNameW) error += " queue=" + Narrow(node->pCommandQueueDebugNameW);
			}
		}
		D3D12_DRED_PAGE_FAULT_OUTPUT pageFault = {};
		if (SUCCEEDED(dred->GetPageFaultAllocationOutput(&pageFault)))
		{
			error += "; pageFaultVA=" + std::to_string(static_cast<unsigned long long>(pageFault.PageFaultVA));
		}
	}

	void RHID3D12Device::AppendDxgiDiagnostics(std::string &error) const
	{
		if (!m_DxgiInfoQueue) return;
		const UINT64 count = m_DxgiInfoQueue->GetNumStoredMessages(DXGI_DEBUG_ALL);
		const UINT64 first = count > 4 ? count - 4 : 0;
		for (UINT64 index = first; index < count; ++index)
		{
			SIZE_T size = 0;
			if (FAILED(m_DxgiInfoQueue->GetMessage(DXGI_DEBUG_ALL, index, nullptr, &size)) || size == 0)
				continue;
			std::vector<unsigned char> bytes(size);
			auto *message = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE *>(bytes.data());
			if (FAILED(m_DxgiInfoQueue->GetMessage(DXGI_DEBUG_ALL, index, message, &size)))
				continue;
			error += "; DXGI id=" + std::to_string(static_cast<int>(message->ID)) + ": "
				+ (message->pDescription ? message->pDescription : "");
		}
	}

	bool RHID3D12Device::CheckDeviceRemoved(const char *operation, std::string &error)
	{
		error.clear();
		if (!m_Device)
		{
			m_DeviceFailed = true;
			error = std::string(operation) + " failed: no D3D12 device";
			FURYE << error;
			return false;
		}
		const HRESULT hr = m_Device->GetDeviceRemovedReason();
		if (SUCCEEDED(hr)) return true;
		m_DeviceFailed = true;
		error = std::string(operation) + " failed: device-removed reason " + HresultText(hr);
		AppendDredContext(error);
		AppendDxgiDiagnostics(error);
		FURYE << error;
		return false;
	}

	size_t RHID3D12Device::GetValidationErrorCount() const
	{
		std::lock_guard<std::mutex> lock(m_ValidationMutex);
		return m_ValidationErrorCount;
	}

	std::vector<std::string> RHID3D12Device::GetValidationMessages() const
	{
		std::lock_guard<std::mutex> lock(m_ValidationMutex);
		return m_ValidationMessages;
	}

	void RHID3D12Device::MessageCallback(D3D12_MESSAGE_CATEGORY category, D3D12_MESSAGE_SEVERITY severity,
		D3D12_MESSAGE_ID id, LPCSTR description, void *context)
	{
		if (severity != D3D12_MESSAGE_SEVERITY_ERROR && severity != D3D12_MESSAGE_SEVERITY_CORRUPTION)
			return;
		auto *self = static_cast<RHID3D12Device *>(context);
		std::lock_guard<std::mutex> lock(self->m_ValidationMutex);
		++self->m_ValidationErrorCount;
		if (self->m_ValidationMessages.size() >= 64) return;
		const char *label = severity == D3D12_MESSAGE_SEVERITY_CORRUPTION ? "corruption" : "error";
		std::string message = "D3D12 validation " + std::string(label)
			+ " category=" + std::to_string(static_cast<int>(category))
			+ " id=" + std::to_string(static_cast<int>(id)) + ": "
			+ (description ? description : "");
		for (char &c : message)
			if (c == '\r' || c == '\n') c = ' ';
		self->m_ValidationMessages.push_back(message);
		FURYE << message;
	}

	bool RHID3D12Device::QueryFeatures(std::string &error)
	{
		const UINT models[] = { 0x68, 0x67, 0x66, 0x65, 0x64, 0x63, 0x62, 0x61, 0x60 };
		for (UINT model : models)
		{
			if (model > D3D_HIGHEST_SHADER_MODEL) continue;
			D3D12_FEATURE_DATA_SHADER_MODEL query = {};
			query.HighestShaderModel = static_cast<D3D_SHADER_MODEL>(model);
			if (SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &query, sizeof(query)))
				&& static_cast<UINT>(query.HighestShaderModel) >= model
				&& static_cast<UINT>(query.HighestShaderModel) > m_Features.shaderModel)
				m_Features.shaderModel = static_cast<UINT>(query.HighestShaderModel);
		}
		if (m_Features.shaderModel < 0x60)
		{
			error = "D3D12 Shader Model 6.0 is unavailable";
			return false;
		}

		D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
		if (!CheckHr(m_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)),
			"CheckFeatureSupport(D3D12_OPTIONS)", error)) return false;
		m_Features.resourceBindingTier = static_cast<uint32_t>(options.ResourceBindingTier);
		m_Features.resourceHeapTier = static_cast<uint32_t>(options.ResourceHeapTier);

		D3D12_FEATURE_DATA_D3D12_OPTIONS1 options1 = {};
		if (SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &options1, sizeof(options1))))
			m_Features.int64ShaderOps = options1.Int64ShaderOps != FALSE;

		D3D12_FEATURE_DATA_D3D12_OPTIONS9 options9 = {};
		if (SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS9, &options9, sizeof(options9))))
			m_Features.atomicInt64OnTypedResource = options9.AtomicInt64OnTypedResourceSupported != FALSE;

		D3D12_FEATURE_DATA_D3D12_OPTIONS11 options11 = {};
		if (SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS11, &options11, sizeof(options11))))
			m_Features.atomicInt64OnDescriptorHeapResource = options11.AtomicInt64OnDescriptorHeapResourceSupported != FALSE;

		m_Features.maxTextureSize = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
		m_Features.maxTextureArrayLayers = D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION;
		m_Features.maxStorageBufferRange = D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM * 1024u * 1024u;
		m_Features.supportsBC = true;
		const DXGI_FORMAT bcFormats[] = {
			DXGI_FORMAT_BC1_UNORM, DXGI_FORMAT_BC2_UNORM, DXGI_FORMAT_BC3_UNORM,
			DXGI_FORMAT_BC4_UNORM, DXGI_FORMAT_BC5_UNORM, DXGI_FORMAT_BC6H_UF16, DXGI_FORMAT_BC7_UNORM
		};
		for (DXGI_FORMAT format : bcFormats)
		{
			D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {};
			support.Format = format;
			if (FAILED(m_Device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)))
				|| (support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) == 0
				|| (support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) == 0)
				m_Features.supportsBC = false;
		}

		m_Caps.NdcDepthZeroToOne = true;
		m_Caps.ClipSpaceYDown = false;
		m_Caps.BackbufferSRGB = true;
		m_Caps.SupportsUnormBackbufferView = true;
		m_Caps.SupportsTexture3D = true;
		m_Caps.SupportsCompressedBC = m_Features.supportsBC;
		m_Caps.MaxTextureSize = static_cast<int>(m_Features.maxTextureSize);
		m_Caps.MaxTextureArrayLayers = static_cast<int>(m_Features.maxTextureArrayLayers);
		m_Caps.MaxStorageBufferRange = m_Features.maxStorageBufferRange;
		return true;
	}

	D3D12_CPU_DESCRIPTOR_HANDLE RHID3D12Device::GetBackbufferRtv(bool unorm) const
	{
		D3D12_CPU_DESCRIPTOR_HANDLE handle = m_RtvHeap->GetCPUDescriptorHandleForHeapStart();
		handle.ptr += static_cast<SIZE_T>(m_CurrentBackbufferIndex * 2 + (unorm ? 1 : 0)) * m_RtvStride;
		return handle;
	}

	D3D12DescriptorArena *RHID3D12Device::GetResourceDescriptorArena()
	{
		return m_FrameContexts[m_FrameContextIndex].ResourceDescriptors.get();
	}

	D3D12DescriptorArena *RHID3D12Device::GetSamplerDescriptorArena()
	{
		return m_FrameContexts[m_FrameContextIndex].SamplerDescriptors.get();
	}

	RHICommandList *RHID3D12Device::GetCommandList()
	{
#if FURY_D3D12_COMMANDS
		if (!m_CommandList) m_CommandList = std::make_shared<D3D12CommandList>(this);
		return m_CommandList.get();
#else
		return nullptr;
#endif
	}

	bool RHID3D12Device::InitUiRenderer()
	{
#if FURY_D3D12_COMMANDS
		if (m_UiRenderer == nullptr) m_UiRenderer = new D3D12ImGui(this);
		if (m_UiRenderer->Initialize()) return true;
		delete m_UiRenderer;
		m_UiRenderer = nullptr;
#endif
		return false;
	}

	void RHID3D12Device::ShutdownUiRenderer()
	{
#if FURY_D3D12_COMMANDS
		if (m_FrameActive) EndFrame();
		if (m_UiRenderer != nullptr) m_UiRenderer->Shutdown();
#endif
	}

	void RHID3D12Device::DrawUiOverlay(void *drawData)
	{
#if FURY_D3D12_COMMANDS
		if (m_UiRenderer != nullptr) m_UiRenderer->Draw(drawData);
#else
		(void)drawData;
#endif
	}

	uintptr_t RHID3D12Device::GetUiTextureId(const RHITextureRef &texture)
	{
#if FURY_D3D12_COMMANDS
		return m_UiRenderer != nullptr ? m_UiRenderer->GetTextureId(texture) : 0;
#else
		(void)texture;
		return 0;
#endif
	}

	void RHID3D12Device::WarmUpUiFontAtlas()
	{
#if FURY_D3D12_COMMANDS
		if (m_UiRenderer != nullptr) m_UiRenderer->WarmUpFontAtlas();
#endif
	}

	D3D12UploadArena *RHID3D12Device::GetUploadArena()
	{
		return m_FrameContexts[m_FrameContextIndex].Uploads.get();
	}

	D3D12TextureRef RHID3D12Device::GetFallbackTexture(TextureType type)
	{
		const int index = std::clamp(static_cast<int>(type), 0, 4);
		if (m_FallbackTextures[index]) return m_FallbackTextures[index];
		RHITextureDesc desc;
		desc.Name = "Fury.D3D12.Fallback." + std::to_string(index);
		desc.Type = static_cast<TextureType>(index);
		desc.Format = TextureFormat::RGBA8;
		desc.Width = 1;
		desc.Height = 1;
		desc.Depth = 1;
		desc.Sampler.Filter = FilterMode::NEAREST;
		desc.Sampler.Wrap = WrapMode::CLAMP_TO_EDGE;
		m_FallbackTextures[index] = D3D12Texture::Create(this, desc);
		if (m_FallbackTextures[index])
		{
			std::vector<unsigned char> white(desc.Type == TextureType::TEXTURE_CUBE_MAP ? 24 : 4, 255);
			m_FallbackTextures[index]->Upload(white.data(), white.size(), 0, -1);
		}
		return m_FallbackTextures[index];
	}

	D3D12MipGenerator *RHID3D12Device::GetMipGenerator()
	{
		if (!m_MipGenerator) m_MipGenerator = std::make_unique<D3D12MipGenerator>(this);
		return m_MipGenerator.get();
	}

	D3D12IndirectContext *RHID3D12Device::GetIndirectContext()
	{
#if FURY_D3D12_COMMANDS
		if (!m_IndirectContext) m_IndirectContext = new D3D12IndirectContext(this);
#endif
		return m_IndirectContext;
	}

	bool RHID3D12Device::RecordResourceCommands(
		const std::function<void(ID3D12GraphicsCommandList *commands)> &record)
	{
		if (HasDeviceFailed() || !record || !m_Queue || !m_Fence) return false;
		if (m_FrameActive)
		{
			record(GetNativeCommandList());
			return true;
		}

		Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commands;
		std::string error;
		if (!CheckHr(m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)),
			"CreateCommandAllocator(resource)", error)
			|| !CheckHr(m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(),
				nullptr, IID_PPV_ARGS(&commands)), "CreateCommandList(resource)", error))
		{
			FURYE << error;
			return false;
		}
		allocator->SetName(L"Fury.D3D12.ResourceAllocator");
		commands->SetName(L"Fury.D3D12.ResourceCommands");
		record(commands.Get());
		if (!CheckHr(commands->Close(), "Close resource command list", error))
		{
			FURYE << error;
			return false;
		}
		ID3D12CommandList *lists[] = { commands.Get() };
		m_Queue->ExecuteCommandLists(1, lists);
		++m_FenceValue;
		RetireNativeResourceForFrame(allocator.Get());
		RetireNativeResourceForFrame(commands.Get());
		if (!CheckHr(m_Queue->Signal(m_Fence.Get(), m_FenceValue), "Signal resource commands", error))
		{
			FURYE << error;
			(void)CheckDeviceRemoved("RecordResourceCommands", error);
			return false;
		}
		return CheckDeviceRemoved("RecordResourceCommands", error);
	}

	RHITextureRef RHID3D12Device::CreateTexture(const RHITextureDesc &desc)
	{
		auto texture = D3D12Texture::Create(this, desc);
#if FURY_D3D12_COMMANDS
		if (m_UiRenderer != nullptr) m_UiRenderer->TrackTexture(texture);
#endif
		return texture;
	}

	void RHID3D12Device::UpdateTexture(const RHITextureRef &texture, const void *data, size_t size,
		int mipLevel, int layer)
	{
		if (texture != nullptr) (void)static_cast<D3D12Texture *>(texture.get())->Upload(data, size, mipLevel, layer);
	}

	bool RHID3D12Device::UpdateTextureLevels(const RHITextureRef &texture,
		const RHITextureLevelUpload *levels, size_t count)
	{
		return texture != nullptr && static_cast<D3D12Texture *>(texture.get())->UploadLevels(levels, count);
	}

	void RHID3D12Device::UpdateTextureFloat32(const RHITextureRef &texture, const float *data,
		size_t componentCount, int mipLevel, int layer)
	{
		if (texture != nullptr)
			static_cast<D3D12Texture *>(texture.get())->UploadFloat32(data, componentCount, mipLevel, layer);
	}

	void RHID3D12Device::UpdateSampler(const RHITextureRef &texture, const RHISamplerDesc &sampler)
	{
		if (texture != nullptr) static_cast<D3D12Texture *>(texture.get())->ApplySampler(sampler);
	}

	void RHID3D12Device::GenerateMipmaps(const RHITextureRef &texture)
	{
		if (texture != nullptr) (void)GetMipGenerator()->GenerateMipmaps(*static_cast<D3D12Texture *>(texture.get()));
#if FURY_D3D12_COMMANDS
		if (m_CommandList) static_cast<D3D12CommandList *>(m_CommandList.get())->OnNativeCommandListReset();
#endif
	}

	RHIGraphicsPipelineRef RHID3D12Device::CreateGraphicsPipeline(const RHIGraphicsPipelineDesc &desc,
		const RHIShaderModuleRef &shaders)
	{
#if FURY_D3D12_SHADER_CACHE
		auto module = std::static_pointer_cast<D3D12ShaderModule>(shaders);
		return module != nullptr && module->IsValid() ? std::make_shared<D3D12GraphicsPipeline>(desc, module) : nullptr;
#else
		(void)desc; (void)shaders;
		return nullptr;
#endif
	}

	RHIRenderTargetSetRef RHID3D12Device::CreateRenderTargetSet(const RHIRenderTargetSetDesc &desc)
	{
		return D3D12RenderTargetSet::Create(this, desc);
	}

	RHIShaderModuleRef RHID3D12Device::CreateShaderModule(const std::string &name,
		const RHIShaderBlob &vertex, const RHIShaderBlob &fragment, const RHIShaderBlob &geometry)
	{
#if FURY_D3D12_SHADER_CACHE
		const auto statsStart = D3D12Stats::Now();
		if (!vertex.IsSource || !fragment.IsSource)
		{
			D3D12ShaderModuleReflection reflection;
			reflection.sidecarJson = vertex.Reflection;
			reflection.vertexOffscreenDxil = vertex.OffscreenData;
			auto module = D3D12ShaderModule::Create(m_Device.Get(), name, vertex, fragment, geometry, reflection);
			RecordShaderLoad(name, 0, D3D12Stats::Microseconds(statsStart));
			return module;
		}
		ShaderCompileInput input;
		input.name = name;
		input.vertexSource.assign(reinterpret_cast<const char *>(vertex.Data.data()), vertex.Data.size());
		input.fragmentSource.assign(reinterpret_cast<const char *>(fragment.Data.data()), fragment.Data.size());
		input.defines = vertex.Defines;
		ShaderModuleCompile compiled;
		bool cacheHit = false;
		std::string error;
		if (!CompileOrLoadD3d12Shader(input, compiled, &cacheHit, error))
		{
			FURYE << name << ": D3D12 shader load failed: " << error;
			return nullptr;
		}
		FURYD << name << ": D3D12 shader " << (cacheHit ? "DDC hit" : "compiled");
		RHIShaderBlob dxilVertex, dxilFragment;
		dxilVertex.Data = compiled.vertex.dxil;
		dxilFragment.Data = compiled.fragment.dxil;
		dxilVertex.IsSource = false;
		dxilFragment.IsSource = false;
		D3D12ShaderModuleReflection reflection;
		reflection.sidecarJson = compiled.d3d12Reflection;
		reflection.vertexOffscreenDxil = compiled.vertex.dxilOffscreen;
		for (const auto &stageInput : compiled.vertex.stageInputs)
			reflection.vertexInputAliases.emplace_back(stageInput.name, stageInput.location);
		auto module = D3D12ShaderModule::Create(m_Device.Get(), name, dxilVertex, dxilFragment, geometry, reflection);
		RecordShaderLoad(name, cacheHit ? 1 : 2, D3D12Stats::Microseconds(statsStart));
		return module;
#else
		(void)name; (void)vertex; (void)fragment; (void)geometry;
		return nullptr;
#endif
	}

	RHIShaderModuleRef RHID3D12Device::CreateComputeModule(const std::string &name, const RHIShaderBlob &compute)
	{
#if FURY_D3D12_SHADER_CACHE
		const auto statsStart = D3D12Stats::Now();
		if (!compute.IsSource)
		{
			D3D12ShaderModuleReflection reflection;
			reflection.sidecarJson = compute.Reflection;
			auto module = D3D12ShaderModule::CreateCompute(m_Device.Get(), name, compute, reflection);
			RecordShaderLoad(name, 0, D3D12Stats::Microseconds(statsStart));
			return module;
		}
		ShaderCompileInput input;
		input.name = name;
		input.computeSource.assign(reinterpret_cast<const char *>(compute.Data.data()), compute.Data.size());
		input.defines = compute.Defines;
		ShaderModuleCompile compiled;
		bool cacheHit = false;
		std::string error;
		if (!CompileOrLoadD3d12Shader(input, compiled, &cacheHit, error))
		{
			FURYE << name << ": D3D12 compute load failed: " << error;
			return nullptr;
		}
		FURYD << name << ": D3D12 compute " << (cacheHit ? "DDC hit" : "compiled");
		RHIShaderBlob dxil;
		dxil.Data = compiled.compute.dxil;
		dxil.IsSource = false;
		D3D12ShaderModuleReflection reflection;
		reflection.sidecarJson = compiled.d3d12Reflection;
		auto module = D3D12ShaderModule::CreateCompute(m_Device.Get(), name, dxil, reflection);
		RecordShaderLoad(name, cacheHit ? 1 : 2, D3D12Stats::Microseconds(statsStart));
		return module;
#else
		(void)name; (void)compute;
		return nullptr;
#endif
	}

	RHIBufferRef RHID3D12Device::CreateBuffer(const RHIBufferDesc &desc, const void *initialData)
	{
		return D3D12Buffer::Create(this, desc, initialData);
	}

	void RHID3D12Device::UpdateBuffer(const RHIBufferRef &buffer, const void *data, size_t size, size_t offset)
	{
		if (buffer != nullptr) static_cast<D3D12Buffer *>(buffer.get())->Update(data, size, offset);
	}

	RHIIndirectBatchRef RHID3D12Device::CreateIndirectBatch(const RHIIndirectBatchDesc &desc)
	{
#if FURY_D3D12_COMMANDS
		if (!m_Caps.SupportsNativeIndirectBatchEncoding) return nullptr;
		auto *context = GetIndirectContext();
		return context != nullptr ? context->CreateBatch(desc) : nullptr;
#else
		(void)desc;
		return nullptr;
#endif
	}

	bool RHID3D12Device::ReadbackBuffer(const RHIBufferReadbackRequest &request, RHIBufferReadbackResult &out)
	{
		out = {};
		out.FrameIndex = request.FrameIndex;
		if (m_FrameActive || HasDeviceFailed()) return false;
		auto source = std::static_pointer_cast<D3D12Buffer>(request.Buffer);
		if (!source || !source->Get() || request.Size == 0 || request.Offset > source->GetCapacity()
			|| request.Size > source->GetCapacity() - request.Offset)
			return false;
		std::string error;
		if (!WaitForGpu(error) || !EnsureReadbackCapacity(request.Size, error) || !ResetReadbackCommands(error))
		{
			FURYE << error;
			return false;
		}
		const D3D12_RESOURCE_STATES previousState = source->GetState();
		source->Transition(m_ReadbackCommandList.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
		m_ReadbackCommandList->CopyBufferRegion(m_ReadbackBuffer.Get(), 0, source->Get(), request.Offset, request.Size);
		source->Transition(m_ReadbackCommandList.Get(), previousState);
		if (!SubmitReadbackCommands(error))
		{
			FURYE << error;
			return false;
		}
		D3D12_RANGE readRange = { 0, static_cast<SIZE_T>(request.Size) };
		void *mapped = nullptr;
		if (!CheckHr(m_ReadbackBuffer->Map(0, &readRange, &mapped), "Map buffer readback", error) || !mapped)
		{
			FURYE << error;
			return false;
		}
		out.Bytes.assign(static_cast<const unsigned char *>(mapped),
			static_cast<const unsigned char *>(mapped) + request.Size);
		D3D12_RANGE writeRange = { 0, 0 };
		m_ReadbackBuffer->Unmap(0, &writeRange);
		return true;
	}

	bool RHID3D12Device::CreateBackbufferViews(std::string &error)
	{
		if (!m_RtvHeap)
		{
			D3D12_DESCRIPTOR_HEAP_DESC heapDesc = {};
			heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
			heapDesc.NumDescriptors = 6;
			heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
			if (!CheckHr(m_Device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_RtvHeap)),
				"CreateDescriptorHeap(RTV)", error)) return false;
			m_RtvStride = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
		}
		for (uint32_t index = 0; index < 3; ++index)
		{
			if (!CheckHr(m_Swapchain->GetBuffer(index, IID_PPV_ARGS(&m_Backbuffers[index])),
				"IDXGISwapChain3::GetBuffer", error)) return false;
			m_BackbufferStates[index] = D3D12_RESOURCE_STATE_PRESENT;
			const std::wstring name = L"Fury.D3D12.Backbuffer." + std::to_wstring(index);
			m_Backbuffers[index]->SetName(name.c_str());
			D3D12_RENDER_TARGET_VIEW_DESC view = {};
			view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
			view.Texture2D.MipSlice = 0;
			D3D12_CPU_DESCRIPTOR_HANDLE handle = m_RtvHeap->GetCPUDescriptorHandleForHeapStart();
			view.Format = m_BackbufferSrgbFormat;
			handle.ptr += static_cast<SIZE_T>(index * 2) * m_RtvStride;
			m_Device->CreateRenderTargetView(m_Backbuffers[index].Get(), &view, handle);
			view.Format = m_BackbufferFormat;
			handle.ptr += m_RtvStride;
			m_Device->CreateRenderTargetView(m_Backbuffers[index].Get(), &view, handle);
		}
		m_CurrentBackbufferIndex = m_Swapchain->GetCurrentBackBufferIndex();
		m_LastPresentedIndex = m_CurrentBackbufferIndex;
		return true;
	}

	bool RHID3D12Device::CreateSwapchain(const RHIWindowInfo &window, std::string &error)
	{
		const char *forced = std::getenv("FURY_D3D12_FORCE_FAILURE");
		if (forced != nullptr && std::strcmp(forced, "surface") == 0)
		{
			error = "D3D12 forced surface creation failure";
			FURYE << error;
			return false;
		}
		if (window.NativeWindow.Type != NativeWindowType::Win32 || window.NativeWindow.Window == 0)
		{
			error = "D3D12 swapchain requires a Win32 native window";
			return false;
		}
		const HWND hwnd = reinterpret_cast<HWND>(window.NativeWindow.Window);
		if (!IsWindow(hwnd))
		{
			error = "D3D12 swapchain received an invalid HWND";
			return false;
		}
		uint32_t width = window.DrawableSize.Width;
		uint32_t height = window.DrawableSize.Height;
		if (width == 0 || height == 0)
		{
			RECT rect = {};
			GetClientRect(hwnd, &rect);
			width = static_cast<uint32_t>(rect.right - rect.left);
			height = static_cast<uint32_t>(rect.bottom - rect.top);
		}
		if (width == 0 || height == 0)
		{
			error = "D3D12 swapchain requires a nonzero drawable size";
			return false;
		}
		m_BackbufferWidth = width;
		m_BackbufferHeight = height;
		m_BackbufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
		m_BackbufferSrgbFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
		m_Vsync = window.Vsync;

		DXGI_SWAP_CHAIN_DESC1 desc = {};
		desc.Width = width;
		desc.Height = height;
		desc.Format = m_BackbufferFormat;
		desc.SampleDesc.Count = 1;
		desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		desc.BufferCount = 3;
		desc.Scaling = DXGI_SCALING_STRETCH;
		desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
		Microsoft::WRL::ComPtr<IDXGISwapChain1> swapchain1;
		if (!CheckHr(m_Factory->CreateSwapChainForHwnd(m_Queue.Get(), hwnd, &desc,
			nullptr, nullptr, &swapchain1), "CreateSwapChainForHwnd", error)) return false;
		m_Factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
		if (!CheckHr(swapchain1.As(&m_Swapchain), "IDXGISwapChain1::QueryInterface(IDXGISwapChain3)", error))
			return false;

		for (auto &context : m_FrameContexts)
		{
			if (!CheckHr(m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&context.Allocator)),
				"CreateCommandAllocator", error)) return false;
			if (!CheckHr(m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, context.Allocator.Get(),
				nullptr, IID_PPV_ARGS(&context.CommandList)), "CreateCommandList", error)) return false;
			if (!CheckHr(context.CommandList->Close(), "Close initial command list", error)) return false;
		}
		return CreateBackbufferViews(error);
	}

	void RHID3D12Device::RetireCompletedFrames()
	{
		if (!m_Fence) return;
		const uint64_t completed = m_Fence->GetCompletedValue();
		for (auto &context : m_FrameContexts)
		{
			if (!context.InFlight || completed < context.FenceValue) continue;
			context.InFlight = false;
			--m_InFlightFrames;
		}
	}

	bool RHID3D12Device::WaitForFrameContext(uint32_t index, std::string &error)
	{
		error.clear();
		D3D12FrameContext &context = m_FrameContexts[index];
		if (!context.InFlight) return true;
		if (m_Fence->GetCompletedValue() < context.FenceValue)
		{
			if (!CheckHr(m_Fence->SetEventOnCompletion(context.FenceValue, m_FenceEvent),
				"SetEventOnCompletion(frame context)", error)) return false;
			if (WaitForSingleObject(m_FenceEvent, 10000) != WAIT_OBJECT_0)
			{
				error = "D3D12 frame context fence wait timed out";
				(void)CheckDeviceRemoved("WaitForFrameContext", error);
				return false;
			}
		}
		context.InFlight = false;
		--m_InFlightFrames;
		return CheckDeviceRemoved("WaitForFrameContext", error);
	}

	bool RHID3D12Device::WaitForGpu(std::string &error)
	{
		if (!m_Queue || !m_Fence || !m_FenceEvent)
		{
			error = "D3D12 fence is unavailable";
			return false;
		}
		++m_DrainWaitCount;
		const uint64_t target = ++m_FenceValue;
		if (!CheckHr(m_Queue->Signal(m_Fence.Get(), target), "ID3D12CommandQueue::Signal", error))
			return false;
		if (m_Fence->GetCompletedValue() < target)
		{
			if (!CheckHr(m_Fence->SetEventOnCompletion(target, m_FenceEvent), "SetEventOnCompletion", error))
				return false;
			if (WaitForSingleObject(m_FenceEvent, 10000) != WAIT_OBJECT_0)
			{
				error = "D3D12 fence wait timed out";
				(void)CheckDeviceRemoved("WaitForGpu", error);
				return false;
			}
		}
		if (!CheckDeviceRemoved("WaitForGpu", error)) return false;
		RetireCompletedFrames();
		RetireDeletedResources();
		return true;
	}

	void RHID3D12Device::RetireNativeResourceForFrame(IUnknown *resource)
	{
		// Native destructors of holders that outlive the device must not touch it.
		if (!resource || g_LiveD3D12Device.load(std::memory_order_acquire) != this) return;
		D3D12Retirement retirement;
		retirement.FenceValue = m_FrameActive ? m_FenceValue + 1 : m_FenceValue;
		retirement.NativeResource = resource;
		m_Retirements.push_back(std::move(retirement));
		m_PeakPendingRetirements = std::max(m_PeakPendingRetirements,
			static_cast<uint32_t>(m_Retirements.size()));
	}

	void RHID3D12Device::RetireCallbackForFrame(std::function<void()> release)
	{
		if (!release || g_LiveD3D12Device.load(std::memory_order_acquire) != this) return;
		D3D12Retirement retirement;
		retirement.FenceValue = m_FrameActive ? m_FenceValue + 1 : m_FenceValue;
		retirement.Release = std::move(release);
		m_Retirements.push_back(std::move(retirement));
		m_PeakPendingRetirements = std::max(m_PeakPendingRetirements,
			static_cast<uint32_t>(m_Retirements.size()));
	}

	void RHID3D12Device::RetainResourceForFrame(const std::shared_ptr<const void> &resource)
	{
		if (!resource || !m_FrameRetainedResources.insert(resource).second) return;
		D3D12Retirement retirement;
		retirement.FenceValue = m_FrameActive ? m_FenceValue + 1 : m_FenceValue;
		retirement.SharedResource = resource;
		m_Retirements.push_back(std::move(retirement));
		m_PeakPendingRetirements = std::max(m_PeakPendingRetirements,
			static_cast<uint32_t>(m_Retirements.size()));
	}

	void RHID3D12Device::RetireDeletedResources()
	{
#if FURY_D3D12_COMMANDS
		if (m_UiRenderer != nullptr) m_UiRenderer->RetireTextures();
#endif
		if (m_Retirements.empty()) return;
		const uint64_t completed = m_Fence ? m_Fence->GetCompletedValue() : UINT64_MAX;
		auto firstPending = std::find_if(m_Retirements.begin(), m_Retirements.end(),
			[completed](const D3D12Retirement &entry) { return entry.FenceValue > completed; });
		std::vector<D3D12Retirement> retired;
		retired.assign(std::make_move_iterator(m_Retirements.begin()), std::make_move_iterator(firstPending));
		m_Retirements.erase(m_Retirements.begin(), firstPending);
		for (auto &entry : retired)
		{
			if (entry.Release) entry.Release();
			++m_RetiredResources;
		}
	}

	void RHID3D12Device::SetBackbufferSize(WindowSize size)
	{
		if (HasDeviceFailed() || !m_Swapchain || size.Width == 0 || size.Height == 0) return;
		if (size.Width == m_BackbufferWidth && size.Height == m_BackbufferHeight) return;
		if (m_FrameActive) EndFrame();
		std::string error;
		if (!WaitForGpu(error))
		{
			m_SwapchainFailed = true;
			FURYE << error;
			return;
		}
		for (auto &buffer : m_Backbuffers) buffer.Reset();
		if (!CheckHr(m_Swapchain->ResizeBuffers(3, size.Width, size.Height, m_BackbufferFormat, 0),
			"IDXGISwapChain3::ResizeBuffers", error))
		{
			m_SwapchainFailed = true;
			FURYE << error;
			return;
		}
		m_BackbufferWidth = size.Width;
		m_BackbufferHeight = size.Height;
		if (!CreateBackbufferViews(error))
		{
			m_SwapchainFailed = true;
			FURYE << error;
		}
	}

	void RHID3D12Device::BeginFrame()
	{
		if (HasDeviceFailed() || !m_Swapchain || m_FrameActive) return;
		BeginFrameTracking();
		RetireCompletedFrames();
		RetireDeletedResources();
		m_CurrentBackbufferIndex = m_Swapchain->GetCurrentBackBufferIndex();
		m_FrameContextIndex = m_CurrentBackbufferIndex;
		D3D12FrameContext &context = m_FrameContexts[m_FrameContextIndex];
		if (context.InFlight)
		{
			++m_BeginFrameWaitCount;
			std::string error;
			if (!WaitForFrameContext(m_FrameContextIndex, error))
			{
				FURYE << error;
				return;
			}
			RetireCompletedFrames();
		}
		context.ResetFenceValue = context.FenceValue;
		HRESULT hr = context.Allocator->Reset();
		if (SUCCEEDED(hr)) hr = context.CommandList->Reset(context.Allocator.Get(), nullptr);
		if (FAILED(hr))
		{
			std::string error;
			(void)CheckHr(hr, "BeginFrame command reset", error);
			FURYE << error;
			return;
		}
		context.ResourceDescriptors->Reset();
		context.SamplerDescriptors->Reset();
		context.Uploads->Reset();
		D3D12_RESOURCE_BARRIER barrier = {};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = m_Backbuffers[m_CurrentBackbufferIndex].Get();
		barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		barrier.Transition.StateBefore = m_BackbufferStates[m_CurrentBackbufferIndex];
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
		context.CommandList->ResourceBarrier(1, &barrier);
		m_BackbufferStates[m_CurrentBackbufferIndex] = D3D12_RESOURCE_STATE_RENDER_TARGET;
		const D3D12_CPU_DESCRIPTOR_HANDLE rtv = GetBackbufferRtv(false);
		context.CommandList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
		m_FrameActive = true;
#if FURY_D3D12_COMMANDS
		if (m_CommandList) static_cast<D3D12CommandList *>(m_CommandList.get())->OnBeginFrame();
#endif
	}

	void RHID3D12Device::EndFrame()
	{
		if (!m_FrameActive) return;
#if FURY_D3D12_COMMANDS
		if (m_CommandList) static_cast<D3D12CommandList *>(m_CommandList.get())->OnEndFrame();
#endif
		if (HasDeviceFailed())
		{
			m_FrameActive = false;
			return;
		}
		D3D12FrameContext &context = m_FrameContexts[m_FrameContextIndex];
		D3D12_RESOURCE_BARRIER barrier = {};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = m_Backbuffers[m_CurrentBackbufferIndex].Get();
		barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
		context.CommandList->ResourceBarrier(1, &barrier);
		m_BackbufferStates[m_CurrentBackbufferIndex] = D3D12_RESOURCE_STATE_PRESENT;
		HRESULT hr = context.CommandList->Close();
		if (SUCCEEDED(hr))
		{
			ID3D12CommandList *lists[] = { context.CommandList.Get() };
			m_Queue->ExecuteCommandLists(1, lists);
		}
		m_FrameActive = false;
		if (FAILED(hr))
		{
			std::string error;
			(void)CheckHr(hr, "EndFrame command close", error);
			FURYE << error;
			return;
		}
		const uint64_t target = ++m_FenceValue;
		context.FenceValue = target;
		context.InFlight = true;
		++m_InFlightFrames;
		++m_SubmittedFrames;
		m_MaxInFlightFrames = std::max(m_MaxInFlightFrames, m_InFlightFrames);
		if (FAILED(m_Queue->Signal(m_Fence.Get(), target)))
		{
			std::string error;
			(void)CheckDeviceRemoved("EndFrame queue signal", error);
			FURYE << error;
		}
		m_FrameRetainedResources.clear();
	}

	bool RHID3D12Device::SplitFrameForReadback(std::string &error)
	{
		if (!m_FrameActive) return true;
		if (HasDeviceFailed()) return false;
		D3D12FrameContext &context = m_FrameContexts[m_FrameContextIndex];
		HRESULT hr = context.CommandList->Close();
		if (SUCCEEDED(hr))
		{
			ID3D12CommandList *lists[] = { context.CommandList.Get() };
			m_Queue->ExecuteCommandLists(1, lists);
		}
		m_FrameActive = false;
		if (FAILED(hr)) return CheckHr(hr, "SplitFrameForReadback command close", error);
		const uint64_t target = ++m_FenceValue;
		context.FenceValue = target;
		context.InFlight = true;
		++m_InFlightFrames;
		++m_SubmittedFrames;
		m_MaxInFlightFrames = std::max(m_MaxInFlightFrames, m_InFlightFrames);
		if (!CheckHr(m_Queue->Signal(m_Fence.Get(), target), "SplitFrameForReadback queue signal", error))
			return false;
		return CheckDeviceRemoved("SplitFrameForReadback", error);
	}

	bool RHID3D12Device::ResumeFrameAfterReadback(std::string &error)
	{
		if (HasDeviceFailed()) return false;
		D3D12FrameContext &context = m_FrameContexts[m_FrameContextIndex];
		if (context.InFlight && !WaitForFrameContext(m_FrameContextIndex, error)) return false;
		RetireCompletedFrames();
		RetireDeletedResources();
		context.ResetFenceValue = context.FenceValue;
		HRESULT hr = context.Allocator->Reset();
		if (SUCCEEDED(hr)) hr = context.CommandList->Reset(context.Allocator.Get(), nullptr);
		if (!CheckHr(hr, "ResumeFrameAfterReadback command reset", error)) return false;
		context.ResourceDescriptors->Reset();
		context.SamplerDescriptors->Reset();
		context.Uploads->Reset();
		m_FrameActive = true;
#if FURY_D3D12_COMMANDS
		if (m_CommandList) static_cast<D3D12CommandList *>(m_CommandList.get())->OnNativeCommandListReset();
#endif
		return true;
	}

	class RHID3D12Device::ReadbackFrameScope
	{
	public:
		ReadbackFrameScope(RHID3D12Device &device)
			: m_Device(device), m_Resume(device.m_FrameActive)
		{
			if (!m_Resume) return;
			std::string error;
			if (!m_Device.SplitFrameForReadback(error)) FURYE << error;
		}

		~ReadbackFrameScope()
		{
			if (!m_Resume) return;
			std::string error;
			if (!m_Device.ResumeFrameAfterReadback(error)) FURYE << error;
		}

	private:
		RHID3D12Device &m_Device;
		bool m_Resume = false;
	};

	bool RHID3D12Device::Readback(const RHITextureRef &ref, RHIPixelData &out)
	{
		out = {};
		if (HasDeviceFailed()) return false;
		auto texture = std::static_pointer_cast<D3D12Texture>(ref);
		if (!texture || !texture->Get() || D3D12EnumMap::BlockEdge(texture->GetDesc().Format) != 1)
			return false;
		ReadbackFrameScope frameScope(*this);
		if (HasDeviceFailed()) return false;
		const auto &desc = texture->GetDesc();
		const unsigned int channels = ChannelCount(desc.Format);
		const TextureFormat storageFormat = D3D12EnumMap::ExpandTo4Channels(desc.Format);
		const unsigned int bytes = D3D12EnumMap::BytesPerBlock(storageFormat);
		if (channels == 0 || bytes == 0) return false;
		const unsigned int slices = desc.Type == TextureType::TEXTURE_3D || desc.Type == TextureType::TEXTURE_2D_ARRAY
			? static_cast<unsigned int>(std::max(desc.Depth, 1))
			: (desc.Type == TextureType::TEXTURE_CUBE_MAP ? 6 : 1);
		struct Copy
		{
			uint32_t Subresource = 0;
			unsigned int Slice = 0;
			D3D12_PLACED_SUBRESOURCE_FOOTPRINT Footprint = {};
			UINT NumRows = 0;
			UINT64 RowSize = 0;
			UINT64 TotalBytes = 0;
		};
		std::vector<Copy> copies;
		std::set<uint32_t> subresources;
		const D3D12_RESOURCE_DESC nativeDesc = texture->Get()->GetDesc();
		UINT64 totalBytes = 0;
		for (unsigned int slice = 0; slice < slices; ++slice)
		{
			Copy copy;
			copy.Slice = slice;
			copy.Subresource = texture->GetSubresourceIndex(0, desc.Type == TextureType::TEXTURE_3D ? 0 : slice);
			totalBytes = (totalBytes + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1)
				& ~static_cast<UINT64>(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
			m_Device->GetCopyableFootprints(&nativeDesc, copy.Subresource, 1, totalBytes,
				&copy.Footprint, &copy.NumRows, &copy.RowSize, &copy.TotalBytes);
			if (desc.Type == TextureType::TEXTURE_3D)
			{
				copy.Footprint.Footprint.Depth = 1;
				copy.TotalBytes = copy.Footprint.Footprint.RowPitch * copy.NumRows;
			}
			totalBytes = copy.Footprint.Offset + copy.TotalBytes;
			subresources.insert(copy.Subresource);
			copies.push_back(copy);
		}
		std::string error;
		if (!WaitForGpu(error) || !EnsureReadbackCapacity(totalBytes, error) || !ResetReadbackCommands(error))
		{
			FURYE << error;
			return false;
		}
		for (uint32_t subresource : subresources)
			RecordResourceTransition(m_ReadbackCommandList.Get(), texture->Get(), subresource,
				texture->GetState(subresource), D3D12_RESOURCE_STATE_COPY_SOURCE);
		for (const auto &copy : copies)
		{
			D3D12_TEXTURE_COPY_LOCATION dest = {};
			dest.pResource = m_ReadbackBuffer.Get();
			dest.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
			dest.PlacedFootprint = copy.Footprint;
			D3D12_TEXTURE_COPY_LOCATION source = {};
			source.pResource = texture->Get();
			source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
			source.SubresourceIndex = copy.Subresource;
			D3D12_BOX box = {};
			const D3D12_BOX *boxPtr = nullptr;
			if (desc.Type == TextureType::TEXTURE_3D)
			{
				box.right = static_cast<UINT>(desc.Width);
				box.bottom = static_cast<UINT>(desc.Height);
				box.front = copy.Slice;
				box.back = copy.Slice + 1;
				boxPtr = &box;
			}
			m_ReadbackCommandList->CopyTextureRegion(&dest, 0, 0, 0, &source, boxPtr);
		}
		for (uint32_t subresource : subresources)
			RecordResourceTransition(m_ReadbackCommandList.Get(), texture->Get(), subresource,
				D3D12_RESOURCE_STATE_COPY_SOURCE, texture->GetState(subresource));
		if (!SubmitReadbackCommands(error))
		{
			FURYE << error;
			return false;
		}
		D3D12_RANGE readRange = { 0, static_cast<SIZE_T>(totalBytes) };
		void *mapped = nullptr;
		if (!CheckHr(m_ReadbackBuffer->Map(0, &readRange, &mapped), "Map texture readback", error) || !mapped)
		{
			FURYE << error;
			return false;
		}
		const size_t imageBytes = static_cast<size_t>(desc.Width) * desc.Height * bytes;
		std::vector<unsigned char> raw(imageBytes * slices);
		for (const auto &copy : copies)
			for (unsigned int row = 0; row < copy.NumRows; ++row)
				std::memcpy(raw.data() + static_cast<size_t>(copy.Slice) * imageBytes
					+ static_cast<size_t>(row) * desc.Width * bytes,
					static_cast<const unsigned char *>(mapped) + copy.Footprint.Offset
					+ static_cast<size_t>(row) * copy.Footprint.Footprint.RowPitch,
					static_cast<size_t>(copy.RowSize));
		D3D12_RANGE writeRange = { 0, 0 };
		m_ReadbackBuffer->Unmap(0, &writeRange);

		out.Width = desc.Width;
		out.Height = desc.Height;
		out.Depth = static_cast<int>(slices);
		out.Format = TextureFormat::RGBA8;
		out.Pixels.resize(static_cast<size_t>(desc.Width) * desc.Height * slices * 4);
		const bool depth = D3D12EnumMap::IsDepthFormat(desc.Format);
		for (size_t pixel = 0; pixel < static_cast<size_t>(desc.Width) * desc.Height * slices; ++pixel)
		{
			const unsigned char *src = raw.data() + pixel * bytes;
			unsigned char *dst = out.Pixels.data() + pixel * 4;
			dst[0] = dst[1] = dst[2] = 0;
			dst[3] = 255;
			if (IsHalfTexture(desc.Format))
			{
				const auto *values = reinterpret_cast<const unsigned short *>(src);
				for (unsigned int channel = 0; channel < channels; ++channel) dst[channel] = To8(HalfToFloat(values[channel]));
			}
			else if (IsFloatTexture(desc.Format))
			{
				const auto *values = reinterpret_cast<const float *>(src);
				for (unsigned int channel = 0; channel < channels; ++channel) dst[channel] = To8(values[channel]);
			}
			else if (desc.Format == TextureFormat::R16 || desc.Format == TextureFormat::RG16
				|| desc.Format == TextureFormat::RGB16 || desc.Format == TextureFormat::RGBA16
				|| desc.Format == TextureFormat::DEPTH16)
			{
				const auto *values = reinterpret_cast<const unsigned short *>(src);
				for (unsigned int channel = 0; channel < channels; ++channel) dst[channel] = values[channel] >> 8;
			}
			else if (desc.Format == TextureFormat::DEPTH24_STENCIL8)
				dst[0] = src[3];
			else
				for (unsigned int channel = 0; channel < channels; ++channel) dst[channel] = src[channel];
			if (channels == 1 || depth) dst[1] = dst[2] = dst[0];
		}
		return true;
	}

	bool RHID3D12Device::ReadbackPixelUInt(const RHITextureRef &ref, int x, int y, unsigned int &out)
	{
		out = 0;
		if (HasDeviceFailed()) return false;
		auto texture = std::static_pointer_cast<D3D12Texture>(ref);
		if (!texture || texture->GetDesc().Format != TextureFormat::R32UI || x < 0 || y < 0
			|| x >= texture->GetDesc().Width || y >= texture->GetDesc().Height)
			return false;
		ReadbackFrameScope frameScope(*this);
		std::string error;
		if (!WaitForGpu(error) || !EnsureReadbackCapacity(4, error) || !ResetReadbackCommands(error))
		{
			FURYE << error;
			return false;
		}
		const uint32_t subresource = texture->GetSubresourceIndex(0, 0);
		const D3D12_RESOURCE_DESC nativeDesc = texture->Get()->GetDesc();
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
		m_Device->GetCopyableFootprints(&nativeDesc, subresource, 1, 0, &footprint, nullptr, nullptr, nullptr);
		RecordResourceTransition(m_ReadbackCommandList.Get(), texture->Get(), subresource,
			texture->GetState(subresource), D3D12_RESOURCE_STATE_COPY_SOURCE);
		D3D12_TEXTURE_COPY_LOCATION dest = {};
		dest.pResource = m_ReadbackBuffer.Get();
		dest.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		dest.PlacedFootprint = footprint;
		D3D12_TEXTURE_COPY_LOCATION source = {};
		source.pResource = texture->Get();
		source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		source.SubresourceIndex = subresource;
		D3D12_BOX box = {};
		box.left = static_cast<UINT>(x);
		box.right = static_cast<UINT>(x + 1);
		box.top = static_cast<UINT>(y);
		box.bottom = static_cast<UINT>(y + 1);
		box.back = 1;
		m_ReadbackCommandList->CopyTextureRegion(&dest, 0, 0, 0, &source, &box);
		RecordResourceTransition(m_ReadbackCommandList.Get(), texture->Get(), subresource,
			D3D12_RESOURCE_STATE_COPY_SOURCE, texture->GetState(subresource));
		if (!SubmitReadbackCommands(error))
		{
			FURYE << error;
			return false;
		}
		D3D12_RANGE readRange = { 0, 4 };
		void *mapped = nullptr;
		if (!CheckHr(m_ReadbackBuffer->Map(0, &readRange, &mapped), "Map pixel readback", error) || !mapped)
		{
			FURYE << error;
			return false;
		}
		std::memcpy(&out, mapped, sizeof(out));
		D3D12_RANGE writeRange = { 0, 0 };
		m_ReadbackBuffer->Unmap(0, &writeRange);
		return true;
	}

	bool RHID3D12Device::EnsureReadbackCapacity(uint64_t size, std::string &error)
	{
		if (size <= m_ReadbackCapacity) return true;
		m_ReadbackBuffer.Reset();
		m_ReadbackCapacity = 0;
		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = D3D12_HEAP_TYPE_READBACK;
		D3D12_RESOURCE_DESC desc = {};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = std::max<UINT64>(size, 1);
		desc.Height = 1;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		if (!CheckHr(m_Device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_ReadbackBuffer)),
			"CreateCommittedResource(readback)", error))
			return false;
		m_ReadbackCapacity = desc.Width;
		return true;
	}

	bool RHID3D12Device::ResetReadbackCommands(std::string &error)
	{
		const HRESULT allocatorResult = m_ReadbackAllocator->Reset();
		const HRESULT commandResult = SUCCEEDED(allocatorResult)
			? m_ReadbackCommandList->Reset(m_ReadbackAllocator.Get(), nullptr) : allocatorResult;
		return CheckHr(commandResult, "Readback command reset", error);
	}

	bool RHID3D12Device::SubmitReadbackCommands(std::string &error)
	{
		if (!CheckHr(m_ReadbackCommandList->Close(), "Close readback command list", error)) return false;
		ID3D12CommandList *lists[] = { m_ReadbackCommandList.Get() };
		m_Queue->ExecuteCommandLists(1, lists);
		return WaitForGpu(error);
	}

	bool RHID3D12Device::ReadbackBackbuffer(RHIPixelData &out)
	{
		out = RHIPixelData{};
		if (HasDeviceFailed() || !m_Swapchain) return false;
		const bool resumeFrame = m_FrameActive;
		ReadbackFrameScope frameScope(*this);
		if (resumeFrame) m_LastPresentedIndex = m_CurrentBackbufferIndex;
		if (HasDeviceFailed()) return false;
		ID3D12Resource *target = GetLastPresentedBackbuffer();
		if (!target) return false;
		const D3D12_RESOURCE_DESC desc = target->GetDesc();
		if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D
			|| desc.Width != m_BackbufferWidth || desc.Height != m_BackbufferHeight
			|| desc.Format != m_BackbufferFormat)
		{
			FURYE << "D3D12 backbuffer readback descriptor mismatch";
			return false;
		}
		std::string error;
		if (!WaitForGpu(error))
		{
			FURYE << error;
			return false;
		}
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
		uint64_t totalBytes = 0;
		m_Device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &totalBytes);
		if (totalBytes > m_ReadbackCapacity)
		{
			m_ReadbackBuffer.Reset();
			m_ReadbackCapacity = 0;
			D3D12_HEAP_PROPERTIES heap = {};
			heap.Type = D3D12_HEAP_TYPE_READBACK;
			D3D12_RESOURCE_DESC bufferDesc = {};
			bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			bufferDesc.Width = totalBytes;
			bufferDesc.Height = 1;
			bufferDesc.DepthOrArraySize = 1;
			bufferDesc.MipLevels = 1;
			bufferDesc.SampleDesc.Count = 1;
			bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			if (!CheckHr(m_Device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
				D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_ReadbackBuffer)),
				"CreateCommittedResource(readback)", error))
			{
				FURYE << error;
				return false;
			}
			m_ReadbackCapacity = totalBytes;
		}
		HRESULT hr = m_ReadbackAllocator->Reset();
		if (SUCCEEDED(hr)) hr = m_ReadbackCommandList->Reset(m_ReadbackAllocator.Get(), nullptr);
		if (FAILED(hr))
		{
			(void)CheckHr(hr, "Readback command reset", error);
			FURYE << error;
			return false;
		}
		D3D12_RESOURCE_BARRIER toCopy = {};
		toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		toCopy.Transition.pResource = target;
		toCopy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		toCopy.Transition.StateBefore = resumeFrame ? D3D12_RESOURCE_STATE_RENDER_TARGET : D3D12_RESOURCE_STATE_PRESENT;
		toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
		m_ReadbackCommandList->ResourceBarrier(1, &toCopy);
		D3D12_TEXTURE_COPY_LOCATION dst = {};
		dst.pResource = m_ReadbackBuffer.Get();
		dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		dst.PlacedFootprint = footprint;
		D3D12_TEXTURE_COPY_LOCATION src = {};
		src.pResource = target;
		src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		src.SubresourceIndex = 0;
		m_ReadbackCommandList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
		D3D12_RESOURCE_BARRIER restoreState = {};
		restoreState.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		restoreState.Transition.pResource = target;
		restoreState.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		restoreState.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
		restoreState.Transition.StateAfter = resumeFrame ? D3D12_RESOURCE_STATE_RENDER_TARGET : D3D12_RESOURCE_STATE_PRESENT;
		m_ReadbackCommandList->ResourceBarrier(1, &restoreState);
		if (!CheckHr(m_ReadbackCommandList->Close(), "Close readback command list", error))
		{
			FURYE << error;
			return false;
		}
		ID3D12CommandList *lists[] = { m_ReadbackCommandList.Get() };
		m_Queue->ExecuteCommandLists(1, lists);
		if (!WaitForGpu(error))
		{
			FURYE << error;
			return false;
		}
		D3D12_RANGE readRange = { 0, static_cast<SIZE_T>(totalBytes) };
		void *mapped = nullptr;
		if (!CheckHr(m_ReadbackBuffer->Map(0, &readRange, &mapped), "Map readback buffer", error) || !mapped)
		{
			FURYE << error;
			return false;
		}
		out.Width = static_cast<int>(m_BackbufferWidth);
		out.Height = static_cast<int>(m_BackbufferHeight);
		out.Depth = 1;
		out.Format = TextureFormat::RGBA8;
		out.Pixels.resize(static_cast<size_t>(out.Width) * out.Height * 4);
		const auto *bytes = static_cast<const unsigned char *>(mapped);
		for (uint32_t row = 0; row < m_BackbufferHeight; ++row)
		{
			const uint32_t sourceRow = m_BackbufferHeight - 1 - row;
			const unsigned char *src = bytes + static_cast<size_t>(sourceRow) * footprint.Footprint.RowPitch;
			unsigned char *dst = out.Pixels.data() + static_cast<size_t>(row) * out.Width * 4;
			for (uint32_t x = 0; x < m_BackbufferWidth; ++x, src += 4, dst += 4)
			{
				const bool bgra = m_BackbufferFormat == DXGI_FORMAT_B8G8R8A8_UNORM
					|| m_BackbufferFormat == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
				dst[0] = bgra ? src[2] : src[0];
				dst[1] = src[1];
				dst[2] = bgra ? src[0] : src[2];
				dst[3] = src[3];
			}
		}
		D3D12_RANGE writeRange = { 0, 0 };
		m_ReadbackBuffer->Unmap(0, &writeRange);
		return true;
	}

	void RHID3D12Device::Present()
	{
		if (HasDeviceFailed()) return;
		if (!m_Swapchain) return;
		if (m_FrameActive) EndFrame();
		m_LastPresentedIndex = m_CurrentBackbufferIndex;
		const HRESULT hr = m_Swapchain->Present(m_Vsync ? 1 : 0, 0);
		if (FAILED(hr))
		{
			std::string error;
			(void)CheckHr(hr, "IDXGISwapChain3::Present", error);
			(void)CheckDeviceRemoved("Present", error);
			FURYE << error;
		}
		RetireCompletedFrames();
		RetireDeletedResources();
	}

	bool RHID3D12Device::Initialize(const RHIWindowInfo &window, std::string &error)
	{
		const bool enableDebugLayer = std::getenv("FURY_D3D12_DEBUG_LAYER") != nullptr;
#if !defined(FURY_BUILD_SHIPPING) || !FURY_BUILD_SHIPPING
		Microsoft::WRL::ComPtr<ID3D12Debug> debug;
		if (enableDebugLayer && SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))) && debug)
			debug->EnableDebugLayer();
		else if (enableDebugLayer)
			FURYW << "D3D12 debug layer is unavailable";
#endif
		UINT factoryFlags = 0;
#if !defined(FURY_BUILD_SHIPPING) || !FURY_BUILD_SHIPPING
		if (enableDebugLayer)
		{
			factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
			if (FAILED(DXGIGetDebugInterface1(0, IID_PPV_ARGS(&m_DxgiInfoQueue))))
				m_DxgiInfoQueue.Reset();
		}
#endif
		HRESULT factoryResult = CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_Factory));
#if !defined(FURY_BUILD_SHIPPING) || !FURY_BUILD_SHIPPING
		if (factoryResult == DXGI_ERROR_SDK_COMPONENT_MISSING)
		{
			FURYW << "DXGI debug component is unavailable; creating a release factory";
			factoryResult = CreateDXGIFactory2(0, IID_PPV_ARGS(&m_Factory));
		}
#endif
		if (!CheckHr(factoryResult, "CreateDXGIFactory2", error))
			return false;

		std::vector<Microsoft::WRL::ComPtr<IDXGIAdapter1>> adapters;
		for (UINT index = 0;; ++index)
		{
			Microsoft::WRL::ComPtr<IDXGIAdapter1> candidate;
			if (m_Factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
				IID_PPV_ARGS(&candidate)) == DXGI_ERROR_NOT_FOUND)
				break;
			adapters.push_back(std::move(candidate));
		}
		for (const auto &candidate : adapters)
		{
			DXGI_ADAPTER_DESC1 desc = {};
			candidate->GetDesc1(&desc);
			const bool software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0
				|| (desc.VendorId == 0x1414 && desc.DeviceId == 0x008C);
			if (software) continue;
			m_Adapter = candidate;
			m_AdapterName = Narrow(desc.Description);
			break;
		}
		if (!m_Adapter)
		{
			error = "No non-WARP D3D12 hardware adapter was found";
			return false;
		}

		if (!CheckHr(D3D12CreateDevice(m_Adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_Device)),
			"D3D12CreateDevice", error)) return false;
		m_Device->SetName(L"Fury.D3D12.Device");

		if (enableDebugLayer)
		{
			Microsoft::WRL::ComPtr<ID3D12DeviceRemovedExtendedDataSettings> dredSettings;
			if (SUCCEEDED(m_Device->QueryInterface(IID_PPV_ARGS(&dredSettings))) && dredSettings)
			{
				dredSettings->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
				dredSettings->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
			}
			Microsoft::WRL::ComPtr<ID3D12DeviceRemovedExtendedDataSettings1> dredSettings1;
			if (SUCCEEDED(m_Device->QueryInterface(IID_PPV_ARGS(&dredSettings1))) && dredSettings1)
				dredSettings1->SetBreadcrumbContextEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
		}

		if (SUCCEEDED(m_Device->QueryInterface(IID_PPV_ARGS(&m_InfoQueue))) && m_InfoQueue)
		{
			m_InfoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE);
			m_InfoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
			if (std::getenv("FURY_D3D12_DISABLE_INFO_CALLBACK") == nullptr
				&& SUCCEEDED(m_InfoQueue->RegisterMessageCallback(&RHID3D12Device::MessageCallback,
					D3D12_MESSAGE_CALLBACK_IGNORE_FILTERS, this, &m_CallbackCookie)))
				m_CallbackRegistered = true;
		}

		D3D12_COMMAND_QUEUE_DESC queueDesc = {};
		queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
		if (!CheckHr(m_Device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_Queue)),
			"CreateCommandQueue(DIRECT)", error)) return false;
		m_Queue->SetName(L"Fury.D3D12.DirectQueue");
		if (!CheckHr(m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_Fence)),
			"CreateFence", error)) return false;
		if (!CheckHr(m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_ReadbackAllocator)),
			"CreateCommandAllocator(readback)", error)) return false;
		if (!CheckHr(m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_ReadbackAllocator.Get(),
			nullptr, IID_PPV_ARGS(&m_ReadbackCommandList)), "CreateCommandList(readback)", error)) return false;
		if (!CheckHr(m_ReadbackCommandList->Close(), "Close readback command list", error)) return false;
		for (auto &context : m_FrameContexts)
		{
			context.ResourceDescriptors = std::make_unique<D3D12DescriptorArena>(this,
				D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1024, 16);
			context.SamplerDescriptors = std::make_unique<D3D12DescriptorArena>(this,
				D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 256, 8);
			context.Uploads = std::make_unique<D3D12UploadArena>(this, 1024 * 1024, 16);
		}
		m_FenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!m_FenceEvent)
		{
			error = "CreateEventW failed for D3D12 fence";
			return false;
		}
		if (!QueryFeatures(error)) return false;
		if ((window.NativeWindow.Type != NativeWindowType::None || window.NativeWindow.Window != 0)
			&& !CreateSwapchain(window, error)) return false;
		if (!CheckDeviceRemoved("D3D12 initialization", error)) return false;

#if FURY_D3D12_COMMANDS
		auto *indirect = GetIndirectContext();
		const bool forceProbeFailure = std::getenv("FURY_D3D12_FORCE_COMPUTE_PROBE_FAILURE") != nullptr;
		std::string probeError;
		bool probeOk = indirect != nullptr && !forceProbeFailure;
		if (probeOk) probeOk = indirect->Initialize("", &probeError);
		if (probeOk) probeOk = indirect->ValidateComputeStorage(&probeError);
		if (!probeOk)
		{
			if (probeError.empty())
				probeError = forceProbeFailure ? "forced failure" : "conversion context unavailable";
			FURYW << "D3D12 compute/indirect validation unavailable; using whole-mesh fallback: " << probeError;
		}
		else
		{
			m_Caps.SupportsCompute = true;
			m_Caps.SupportsSSBO = true;
			indirect->ApplyCapabilities(m_Caps);
			FURYI << "D3D12 compute/storage and indirect execution probes passed";
		}
#endif

		FURYI << "D3D12 adapter: " << m_AdapterName
			<< "; SM=0x" << std::hex << m_Features.shaderModel << std::dec
			<< "; Int64=" << m_Features.int64ShaderOps
			<< "; typedAtomic64=" << m_Features.atomicInt64OnTypedResource
			<< "; descriptorAtomic64=" << m_Features.atomicInt64OnDescriptorHeapResource
			<< "; bindingTier=" << m_Features.resourceBindingTier
			<< "; heapTier=" << m_Features.resourceHeapTier;
		return true;
	}

	RHIDevice *CreateD3D12Device(const RHIWindowInfo &window)
	{
		std::unique_ptr<RHID3D12Device> device(new RHID3D12Device());
		std::string error;
		if (!device->Initialize(window, error))
		{
			FURYE << "D3D12 device initialization failed"
				<< (device->GetAdapterName().empty() ? "" : " on " + device->GetAdapterName()) << ": " << error;
			return nullptr;
		}
		return device.release();
	}
}

#endif // FURY_RHI_D3D12
