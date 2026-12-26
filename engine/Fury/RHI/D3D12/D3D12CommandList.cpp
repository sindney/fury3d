#include "Fury/RHI/D3D12/D3D12CommandList.h"

#if FURY_RHI_D3D12

#include "Fury/Log.h"
#include "Fury/RenderMetrics.h"
#include "Fury/RHI/D3D12/D3D12EnumMap.h"
#include "Fury/RHI/D3D12/D3D12Indirect.h"
#include "Fury/RHI/D3D12/D3D12MipGeneration.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace fury
{
	namespace
	{
		constexpr D3D12_RESOURCE_STATES kShaderReadState =
			D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
		constexpr unsigned int kSitTexture = 2;

		bool ClearColorBits(ClearMode mode)
		{
			return mode == ClearMode::COLOR || mode == ClearMode::COLOR_DEPTH
				|| mode == ClearMode::COLOR_STENCIL || mode == ClearMode::COLOR_DEPTH_STENCIL;
		}

		bool ClearDepthBits(ClearMode mode)
		{
			return mode == ClearMode::DEPTH || mode == ClearMode::COLOR_DEPTH
				|| mode == ClearMode::STENCIL_DEPTH || mode == ClearMode::COLOR_DEPTH_STENCIL;
		}

		bool ClearStencilBits(ClearMode mode)
		{
			return mode == ClearMode::STENCIL || mode == ClearMode::COLOR_STENCIL
				|| mode == ClearMode::STENCIL_DEPTH || mode == ClearMode::COLOR_DEPTH_STENCIL;
		}

		D3D12_CPU_DESCRIPTOR_HANDLE OffsetCpu(D3D12_CPU_DESCRIPTOR_HANDLE start, uint32_t stride, uint32_t index)
		{
			start.ptr += static_cast<SIZE_T>(stride) * index;
			return start;
		}

		D3D12_GPU_DESCRIPTOR_HANDLE OffsetGpu(D3D12_GPU_DESCRIPTOR_HANDLE start, uint32_t stride, uint32_t index)
		{
			start.ptr += static_cast<UINT64>(stride) * index;
			return start;
		}

		TextureType FallbackTypeForDimension(uint32_t dimension)
		{
			switch (dimension)
			{
			case D3D12_SRV_DIMENSION_TEXTURE1D: return TextureType::TEXTURE_1D;
			case D3D12_SRV_DIMENSION_TEXTURE2DARRAY: return TextureType::TEXTURE_2D_ARRAY;
			case D3D12_SRV_DIMENSION_TEXTURE3D: return TextureType::TEXTURE_3D;
			case D3D12_SRV_DIMENSION_TEXTURECUBE: return TextureType::TEXTURE_CUBE_MAP;
			default: return TextureType::TEXTURE_2D;
			}
		}

		uint32_t VertexFormatBytes(RHIVertexFormat format)
		{
			switch (format)
			{
			case RHIVertexFormat::FLOAT: return 4;
			case RHIVertexFormat::FLOAT2: return 8;
			case RHIVertexFormat::FLOAT3: return 12;
			default: return 16;
			}
		}

		RHIVertexFormat FormatFromMask(uint32_t mask)
		{
			switch (mask)
			{
			case 1: return RHIVertexFormat::FLOAT;
			case 3: return RHIVertexFormat::FLOAT2;
			case 7: return RHIVertexFormat::FLOAT3;
			default: return RHIVertexFormat::FLOAT4;
			}
		}

		void TransitionRawBuffer(ID3D12GraphicsCommandList *commands, ID3D12Resource *resource,
			D3D12_RESOURCE_STATES &state, D3D12_RESOURCE_STATES next)
		{
			if (commands == nullptr || resource == nullptr || state == next) return;
			D3D12_RESOURCE_BARRIER barrier = {};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = resource;
			barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			barrier.Transition.StateBefore = state;
			barrier.Transition.StateAfter = next;
			commands->ResourceBarrier(1, &barrier);
			state = next;
		}

		void LogRejectionThrottled(const std::string &message)
		{
			static unsigned int s_RejectionLogs = 0;
			if (s_RejectionLogs++ < 16) FURYE << message;
		}

		void LogMissingResourceThrottled(const std::string &message)
		{
			static unsigned int s_MissingLogs = 0;
			if (s_MissingLogs++ < 16) FURYW << message;
		}
	}

	D3D12CommandList::D3D12CommandList(RHID3D12Device *device)
		: m_Device(device), m_PipelineCache(device != nullptr ? device->GetNativeDevice() : nullptr)
	{
		m_Viewport = { 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f };
		m_Scissor = { 0, 0, 1, 1 };
		if (m_Device != nullptr && m_Device->GetBackbuffer() != nullptr)
		{
			m_Backbuffer = true;
			m_TargetWidth = static_cast<int>(m_Device->GetBackbufferWidth());
			m_TargetHeight = static_cast<int>(m_Device->GetBackbufferHeight());
		}
		UpdateTargetFormats();
		ResetTargetViewport();

		if (m_Device != nullptr && m_Device->GetNativeDevice() != nullptr)
		{
			RHIBufferDesc dummyDesc;
			dummyDesc.Name = "D3D12CommandList.DummyUav";
			dummyDesc.Type = RHIBufferType::STORAGE;
			dummyDesc.Stride = 4;
			dummyDesc.Size = 256;
			unsigned char zeros[256] = {};
			m_DummyBuffer = D3D12Buffer::Create(m_Device, dummyDesc, zeros);

			dummyDesc.Name = "D3D12CommandList.DummySrv";
			dummyDesc.Type = RHIBufferType::VERTEX;
			m_DummySrvBuffer = D3D12Buffer::Create(m_Device, dummyDesc, zeros);
		}
	}

	D3D12CommandList::~D3D12CommandList()
	{
		m_DummyBuffer.reset();
		m_DummySrvBuffer.reset();
		m_ConstantsBuffer.reset();
		if (m_Device != nullptr)
		{
			if (m_ComparisonSamplerHeap)
			{
				m_Device->RetireNativeResourceForFrame(m_ComparisonSamplerHeap.Get());
				m_ComparisonSamplerHeap.Reset();
			}
			if (m_LoopClosureIndex)
			{
				m_Device->RetireNativeResourceForFrame(m_LoopClosureIndex.Get());
				m_LoopClosureIndex.Reset();
			}
		}
	}

	void D3D12CommandList::Retain(const std::shared_ptr<const void> &resource) const
	{
		if (m_Device != nullptr && resource) m_Device->RetainResourceForFrame(resource);
	}

	void D3D12CommandList::OnBeginFrame()
	{
		m_TargetStack.clear();
		m_ActiveUavBuffers.clear();
		m_Targets = nullptr;
		m_Backbuffer = m_Device != nullptr && m_Device->GetBackbuffer() != nullptr;
		m_TargetWidth = m_Device != nullptr ? static_cast<int>(m_Device->GetBackbufferWidth()) : 0;
		m_TargetHeight = m_Device != nullptr ? static_cast<int>(m_Device->GetBackbufferHeight()) : 0;
		m_ScissorEnabled = false;
		UpdateTargetFormats();
		ResetTargetViewport();
		OnNativeCommandListReset();
	}

	void D3D12CommandList::OnEndFrame()
	{
		EndRenderTargets();
		m_TargetStack.clear();
		m_ActiveUavBuffers.clear();
	}

	void D3D12CommandList::InvalidateGraphicsBindings()
	{
		m_BoundGraphicsPso = nullptr;
		m_BoundGraphicsRootSignature = nullptr;
		m_BoundTopology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
	}

	void D3D12CommandList::OnNativeCommandListReset()
	{
		InvalidateGraphicsBindings();
		m_BoundComputeRootSignature = nullptr;
		if (m_Device != nullptr && m_Device->IsFrameActive()) BindTargetViews();
	}

	void D3D12CommandList::UpdateTargetFormats()
	{
		m_DepthFormat = DXGI_FORMAT_UNKNOWN;
		m_State.DsvFormat = DXGI_FORMAT_UNKNOWN;
		if (m_Backbuffer && m_Device != nullptr)
		{
			m_State.Offscreen = false;
			m_State.NumRenderTargets = 1;
			m_State.RtvFormats.fill(DXGI_FORMAT_UNKNOWN);
			DXGI_FORMAT format = m_SRGBWriteEnabled ? m_Device->GetBackbufferSrgbFormat()
				: m_Device->GetBackbufferFormat();
			if (format == DXGI_FORMAT_UNKNOWN) format = m_Device->GetBackbufferFormat();
			m_State.RtvFormats[0] = format;
		}
		else if (m_Targets != nullptr)
		{
			m_State.Offscreen = true;
			std::vector<DXGI_FORMAT> formats;
			const unsigned int colorCount = m_Targets->GetColorCount();
			for (unsigned int i = 0; i < colorCount; ++i)
			{
				auto texture = std::static_pointer_cast<D3D12Texture>(m_Targets->GetColorTexture(i));
				formats.push_back(texture != nullptr ? D3D12EnumMap::PixelFormat(texture->GetDesc().Format)
					: DXGI_FORMAT_UNKNOWN);
			}
			m_State.SetColorTargets(formats);
			if (m_Targets->HasDepth())
			{
				auto depth = std::static_pointer_cast<D3D12Texture>(m_Targets->GetDepthTexture());
				if (depth != nullptr)
				{
					m_DepthFormat = D3D12EnumMap::PixelFormat(depth->GetDesc().Format);
					m_State.DsvFormat = m_DepthFormat;
				}
			}
		}
		else
		{
			m_State.NumRenderTargets = 0;
			m_State.RtvFormats.fill(DXGI_FORMAT_UNKNOWN);
		}
	}

	void D3D12CommandList::ResetTargetViewport()
	{
		SetViewport(0, 0, std::max(1, m_TargetWidth), std::max(1, m_TargetHeight));
	}

	void D3D12CommandList::SetViewport(int x, int y, int width, int height)
	{
		const float topLeftY = m_State.Offscreen ? static_cast<float>(y)
			: static_cast<float>(m_TargetHeight - (y + height));
		m_Viewport = { static_cast<float>(x), topLeftY, static_cast<float>(width),
			static_cast<float>(height), 0.0f, 1.0f };
		if (width <= 0 || height <= 0 || m_Device == nullptr || !m_Device->IsFrameActive()) return;
		ID3D12GraphicsCommandList *commands = m_Device != nullptr ? m_Device->GetNativeCommandList() : nullptr;
		if (commands != nullptr) commands->RSSetViewports(1, &m_Viewport);
	}

	void D3D12CommandList::UpdateNativeScissor()
	{
		if (!m_ScissorEnabled || m_TargetWidth <= 0 || m_TargetHeight <= 0)
		{
			m_Scissor = { 0, 0, std::max(0, m_TargetWidth), std::max(0, m_TargetHeight) };
		}
		else
		{
			const long long left = std::max<long long>(0, m_ScissorX);
			long long right = std::min<long long>(m_TargetWidth,
				static_cast<long long>(m_ScissorX) + std::max(0, m_ScissorW));
			const long long y0 = std::max<long long>(0, m_ScissorY);
			long long y1 = std::min<long long>(m_TargetHeight,
				static_cast<long long>(m_ScissorY) + std::max(0, m_ScissorH));
			if (right < left) right = left;
			if (y1 < y0) y1 = y0;
			const long long top = m_State.Offscreen ? y0 : (m_TargetHeight - y1);
			const long long bottom = m_State.Offscreen ? y1 : (m_TargetHeight - y0);
			m_Scissor = { static_cast<LONG>(left), static_cast<LONG>(top),
				static_cast<LONG>(right), static_cast<LONG>(bottom) };
		}
		ID3D12GraphicsCommandList *commands = m_Device != nullptr && m_Device->IsFrameActive()
			? m_Device->GetNativeCommandList() : nullptr;
		if (commands != nullptr) commands->RSSetScissorRects(1, &m_Scissor);
	}

	void D3D12CommandList::SetScissor(bool enabled, int x, int y, int width, int height)
	{
		m_ScissorEnabled = enabled;
		m_ScissorX = x;
		m_ScissorY = y;
		m_ScissorW = width;
		m_ScissorH = height;
		UpdateNativeScissor();
	}

	bool D3D12CommandList::IsCurrentAttachment(const D3D12Texture *texture) const
	{
		if (texture == nullptr || m_Targets == nullptr) return false;
		for (unsigned int i = 0; i < m_Targets->GetColorCount(); ++i)
			if (m_Targets->GetColorTexture(i).get() == texture) return true;
		return m_Targets->GetDepthTexture().get() == texture;
	}

	void D3D12CommandList::BindTargetViews()
	{
		ID3D12GraphicsCommandList *commands = m_Device != nullptr ? m_Device->GetNativeCommandList() : nullptr;
		if (commands == nullptr) return;
		if (m_Backbuffer)
		{
			D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_Device->GetBackbufferRtv(!m_SRGBWriteEnabled);
			commands->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
		}
		else if (m_Targets != nullptr)
		{
			const unsigned int colorCount = std::min<unsigned int>(m_Targets->GetColorCount(),
				D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT);
			D3D12_CPU_DESCRIPTOR_HANDLE rtvs[D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
			for (unsigned int i = 0; i < colorCount; ++i)
			{
				rtvs[i] = m_Targets->GetAttachmentView(i);
				auto texture = std::static_pointer_cast<D3D12Texture>(m_Targets->GetColorTexture(i));
				if (texture != nullptr)
					texture->Transition(commands, m_Targets->GetAttachmentSubresource(i),
						D3D12_RESOURCE_STATE_RENDER_TARGET);
			}
			D3D12_CPU_DESCRIPTOR_HANDLE dsv = {};
			const D3D12_CPU_DESCRIPTOR_HANDLE *dsvPtr = nullptr;
			if (m_Targets->HasDepth())
			{
				dsv = m_Targets->GetAttachmentView(m_Targets->GetColorCount());
				auto depth = std::static_pointer_cast<D3D12Texture>(m_Targets->GetDepthTexture());
				if (depth != nullptr) depth->TransitionAll(commands, D3D12_RESOURCE_STATE_DEPTH_WRITE);
				if (dsv.ptr != 0) dsvPtr = &dsv;
			}
			commands->OMSetRenderTargets(colorCount, colorCount > 0 ? rtvs : nullptr, FALSE, dsvPtr);
		}
		if (m_Viewport.Width > 0.0f && m_Viewport.Height > 0.0f)
			commands->RSSetViewports(1, &m_Viewport);
		UpdateNativeScissor();
	}

	void D3D12CommandList::BeginRenderTargets(const RHIRenderTargetSetRef &targets, ClearMode clear, const Color &clearColor)
	{
		if (targets == nullptr || m_Device == nullptr) return;
		EndRenderTargets();
		m_Targets = std::static_pointer_cast<D3D12RenderTargetSet>(targets);
		m_Backbuffer = false;
		m_TargetWidth = m_Targets->GetWidth();
		m_TargetHeight = m_Targets->GetHeight();
		Retain(targets);
		for (unsigned int i = 0; i < m_Targets->GetColorCount(); ++i)
		{
			RHITextureRef texture = m_Targets->GetColorTexture(i);
			Retain(texture);
			if (texture) m_Device->TrackRenderTarget(texture);
		}
		if (m_Targets->GetDepthTexture() != nullptr)
		{
			RHITextureRef depth = m_Targets->GetDepthTexture();
			Retain(depth);
			m_Device->TrackRenderTarget(depth);
		}
		UpdateTargetFormats();
		ResetTargetViewport();
		BindTargetViews();
		ClearAttachments(clear, clearColor, false, 0);
	}

	void D3D12CommandList::BeginBackbuffer(int width, int height, ClearMode clear, const Color &clearColor)
	{
		if (m_Device == nullptr) return;
		EndRenderTargets();
		m_Backbuffer = true;
		m_Targets = nullptr;
		m_TargetWidth = width > 0 ? width : static_cast<int>(m_Device->GetBackbufferWidth());
		m_TargetHeight = height > 0 ? height : static_cast<int>(m_Device->GetBackbufferHeight());
		UpdateTargetFormats();
		ResetTargetViewport();
		BindTargetViews();
		ClearAttachments(clear, clearColor, false, 0);
	}

	void D3D12CommandList::EndRenderTargets()
	{
		if (m_Device != nullptr && !m_Backbuffer && m_Targets != nullptr)
		{
			ID3D12GraphicsCommandList *commands = m_Device->GetNativeCommandList();
			if (commands != nullptr)
			{
				for (unsigned int i = 0; i < m_Targets->GetColorCount(); ++i)
				{
					auto texture = std::static_pointer_cast<D3D12Texture>(m_Targets->GetColorTexture(i));
					if (texture != nullptr) texture->TransitionAll(commands, kShaderReadState);
				}
				if (m_Targets->HasDepth())
				{
					auto depth = std::static_pointer_cast<D3D12Texture>(m_Targets->GetDepthTexture());
					if (depth != nullptr) depth->TransitionAll(commands, kShaderReadState);
				}
			}
		}
		m_Targets = nullptr;
		m_Backbuffer = false;
		m_TargetWidth = 0;
		m_TargetHeight = 0;
		UpdateTargetFormats();
	}

	bool D3D12CommandList::HasDepthAttachment() const
	{
		return m_DepthFormat != DXGI_FORMAT_UNKNOWN;
	}

	void D3D12CommandList::ClearAttachments(ClearMode mode, const Color &color, bool clearUInt, unsigned int uintValue)
	{
		ID3D12GraphicsCommandList *commands = m_Device != nullptr ? m_Device->GetNativeCommandList() : nullptr;
		if (commands == nullptr) return;
		const float colorValues[4] = { color.r, color.g, color.b, color.a };
		if (m_Backbuffer)
		{
			if (ClearColorBits(mode) && !clearUInt)
				commands->ClearRenderTargetView(m_Device->GetBackbufferRtv(!m_SRGBWriteEnabled),
					colorValues, 0, nullptr);
			return;
		}
		if (m_Targets == nullptr) return;
		auto clearAttachment = [&](unsigned int index, bool depth, D3D12_CLEAR_FLAGS flags) {
			const bool layered = m_Targets->IsAttachmentLayered(index);
			const unsigned int layers = layered ? m_Targets->GetAttachmentLayerCount(index) : 1;
			const auto texture = std::static_pointer_cast<D3D12Texture>(depth
				? m_Targets->GetDepthTexture() : m_Targets->GetColorTexture(index));
			for (unsigned int layer = 0; layer < layers; ++layer)
			{
				if (layered)
				{
					if (texture->GetDesc().Type == TextureType::TEXTURE_CUBE_MAP)
						m_Targets->SetAttachmentCubeFace(index, static_cast<int>(layer));
					else
						m_Targets->SetAttachmentLayer(index, static_cast<int>(layer));
				}
				const D3D12_CPU_DESCRIPTOR_HANDLE view = m_Targets->GetAttachmentView(index);
				if (view.ptr == 0) continue;
				texture->Transition(commands, m_Targets->GetAttachmentSubresource(index),
					depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET);
				if (depth)
					commands->ClearDepthStencilView(view, flags, 1.0f, 0, 0, nullptr);
				else if (clearUInt)
				{
					const unsigned int values[4] = { uintValue, uintValue, uintValue, uintValue };
					commands->ClearRenderTargetView(view, reinterpret_cast<const float *>(values), 0, nullptr);
				}
				else
					commands->ClearRenderTargetView(view, colorValues, 0, nullptr);
			}
			if (layered)
			{
				m_Targets->SetAttachmentLayer(index, -1);
				m_Targets->SetAttachmentCubeFace(index, -1);
			}
		};
		for (unsigned int i = 0; i < m_Targets->GetColorCount(); ++i)
		{
			if (!ClearColorBits(mode)) break;
			if (clearUInt && i != 0) continue;
			clearAttachment(i, false, D3D12_CLEAR_FLAG_DEPTH);
		}
		if (!clearUInt && m_Targets->HasDepth())
		{
			auto depth = std::static_pointer_cast<D3D12Texture>(m_Targets->GetDepthTexture());
			const bool stencilFormat = depth != nullptr
				&& D3D12EnumMap::IsStencilFormat(depth->GetDesc().Format);
			const D3D12_CLEAR_FLAGS flags = static_cast<D3D12_CLEAR_FLAGS>(
				(ClearDepthBits(mode) ? D3D12_CLEAR_FLAG_DEPTH : 0)
				| (ClearStencilBits(mode) && stencilFormat ? D3D12_CLEAR_FLAG_STENCIL : 0));
			if (flags != 0) clearAttachment(m_Targets->GetColorCount(), true, flags);
		}
	}

	void D3D12CommandList::Clear(ClearMode mode, const Color &color)
	{
		ClearAttachments(mode, color, false, 0);
	}

	void D3D12CommandList::ClearColorUInt(unsigned int value)
	{
		ClearAttachments(ClearMode::COLOR, Color(0, 0, 0, 1), true, value);
	}

	void D3D12CommandList::AdoptModule(const D3D12ShaderModuleRef &module)
	{
		if (m_CurrentModule == module) return;
		m_CurrentModule = module;
		m_Uniforms.Reset(module);
	}

	void D3D12CommandList::SetPipeline(const RHIGraphicsPipelineRef &pipeline)
	{
		m_CurrentPipeline = pipeline != nullptr
			? std::static_pointer_cast<D3D12GraphicsPipeline>(pipeline) : nullptr;
		AdoptModule(m_CurrentPipeline != nullptr
			? std::static_pointer_cast<D3D12ShaderModule>(m_CurrentPipeline->GetShaders()) : nullptr);
		if (m_CurrentPipeline != nullptr)
			m_State.SetFromDesc(m_CurrentPipeline->GetDesc());
		m_TextureCursor = 0;
		Retain(pipeline);
	}

	void D3D12CommandList::BindShaderModule(const RHIShaderModuleRef &module)
	{
		m_CurrentPipeline = nullptr;
		AdoptModule(module != nullptr ? std::static_pointer_cast<D3D12ShaderModule>(module) : nullptr);
		m_TextureCursor = 0;
		Retain(module);
	}

	void D3D12CommandList::SetRasterState(BlendMode blend, CompareMode depthFunc, bool depthTest, bool depthWrite, CullMode cull)
	{
		m_State.SetBlendMode(blend);
		m_State.SetDepthState(depthFunc, depthTest, depthWrite);
		m_State.Cull = cull;
	}

	void D3D12CommandList::SetBlendMode(BlendMode mode) { m_State.SetBlendMode(mode); }

	void D3D12CommandList::SetDepthState(CompareMode func, bool test, bool write)
	{
		m_State.SetDepthState(func, test, write);
	}

	void D3D12CommandList::SetCullMode(CullMode mode) { m_State.Cull = mode; }
	void D3D12CommandList::SetColorWriteEnabled(bool enabled) { m_State.SetColorWrite(enabled); }

	void D3D12CommandList::SetBlendEnabled(unsigned int attachment, bool enabled)
	{
		if (attachment < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT) m_State.BlendEnabled[attachment] = enabled;
	}

	void D3D12CommandList::SetSRGBWriteEnabled(bool enabled)
	{
		if (m_SRGBWriteEnabled == enabled) return;
		m_SRGBWriteEnabled = enabled;
		if (m_Backbuffer)
		{
			UpdateTargetFormats();
			BindTargetViews();
		}
	}

	void D3D12CommandList::PushRenderTarget()
	{
		TargetState state;
		state.Targets = m_Targets;
		state.Backbuffer = m_Backbuffer;
		state.Width = m_TargetWidth;
		state.Height = m_TargetHeight;
		state.Viewport = m_Viewport;
		state.Scissor = m_Scissor;
		state.ScissorEnabled = m_ScissorEnabled;
		state.ScissorX = m_ScissorX;
		state.ScissorY = m_ScissorY;
		state.ScissorW = m_ScissorW;
		state.ScissorH = m_ScissorH;
		state.SRGBWrite = m_SRGBWriteEnabled;
		m_TargetStack.push_back(state);
	}

	void D3D12CommandList::PopRenderTarget()
	{
		if (m_TargetStack.empty()) return;
		const TargetState state = m_TargetStack.back();
		m_TargetStack.pop_back();
		m_Targets = state.Targets;
		m_Backbuffer = state.Backbuffer;
		m_TargetWidth = state.Width;
		m_TargetHeight = state.Height;
		m_Viewport = state.Viewport;
		m_Scissor = state.Scissor;
		m_ScissorEnabled = state.ScissorEnabled;
		m_ScissorX = state.ScissorX;
		m_ScissorY = state.ScissorY;
		m_ScissorW = state.ScissorW;
		m_ScissorH = state.ScissorH;
		m_SRGBWriteEnabled = state.SRGBWrite;
		UpdateTargetFormats();
		BindTargetViews();
	}

	void D3D12CommandList::SetPrimitiveMode(RHIPrimitiveMode mode) { m_State.Primitive = mode; }
	void D3D12CommandList::SetFillMode(RHIFillMode mode) { m_State.Fill = mode; }

	void D3D12CommandList::SetDepthBias(float factor, float units)
	{
		m_State.SetDepthBias(factor, units);
	}

	void D3D12CommandList::SetVertexBuffer(const RHIBufferRef &buffer, unsigned int stream)
	{
		if (stream >= MAX_VERTEX_STREAMS) return;
		m_VertexStreams[stream] = buffer != nullptr ? std::static_pointer_cast<D3D12Buffer>(buffer) : nullptr;
		Retain(buffer);
	}

	void D3D12CommandList::SetIndexBuffer(const RHIBufferRef &buffer)
	{
		m_IndexBuffer = buffer != nullptr ? std::static_pointer_cast<D3D12Buffer>(buffer) : nullptr;
		Retain(buffer);
	}

	void D3D12CommandList::SetMeshGeometry(const RHIMeshGeometryDesc &desc)
	{
		m_MeshChannelCount = std::min(desc.ChannelCount, RHIMeshGeometryDesc::MAX_CHANNELS);
		for (int i = 0; i < m_MeshChannelCount; ++i)
		{
			m_MeshChannels[i] = desc.Channels[i];
			Retain(desc.Channels[i].Buffer);
		}
	}

	void D3D12CommandList::SetInstanceMatrixStream(const RHIBufferRef &buffer, const char *const attrNames[4])
	{
		m_InstanceBuffer = buffer != nullptr ? std::static_pointer_cast<D3D12Buffer>(buffer) : nullptr;
		m_HasInstanceStream = buffer != nullptr;
		if (attrNames != nullptr)
			for (int i = 0; i < 4; ++i)
				m_InstanceAttrNames[i] = attrNames[i] != nullptr ? attrNames[i] : "";
		Retain(buffer);
	}

	void D3D12CommandList::SetStorageBuffer(unsigned int binding, const RHIBufferRef &buffer)
	{
		if (buffer == nullptr) m_StorageBuffers.erase(binding);
		else m_StorageBuffers[binding] = std::static_pointer_cast<D3D12Buffer>(buffer);
		Retain(buffer);
	}

	void D3D12CommandList::SetStorageBufferNamed(const char *name, unsigned int binding, const RHIBufferRef &buffer)
	{
		if (name == nullptr)
		{
			SetStorageBuffer(binding, buffer);
			return;
		}
		if (buffer == nullptr)
		{
			m_NamedStorageBuffers.erase(name);
			m_StorageBuffers.erase(binding);
		}
		else
		{
			m_NamedStorageBuffers[name] = std::static_pointer_cast<D3D12Buffer>(buffer);
			m_StorageBuffers[binding] = std::static_pointer_cast<D3D12Buffer>(buffer);
		}
		Retain(buffer);
	}

	D3D12BufferRef D3D12CommandList::ResolveStorageBuffer(const D3D12SidecarResource &resource) const
	{
		auto named = m_NamedStorageBuffers.find(resource.name);
		if (named != m_NamedStorageBuffers.end() && named->second != nullptr) return named->second;
		auto numeric = m_StorageBuffers.find(resource.bindPoint);
		if (numeric != m_StorageBuffers.end()) return numeric->second;
		return nullptr;
	}

	void D3D12CommandList::ClearStorageBuffer(const RHIBufferRef &buffer, std::uint32_t value)
	{
		auto native = std::static_pointer_cast<D3D12Buffer>(buffer);
		if (m_Device == nullptr || native == nullptr || native->Get() == nullptr
			|| native->GetDesc().Size < sizeof(uint32_t)) return;
		D3D12_CPU_DESCRIPTOR_HANDLE srcUav = native->GetUnorderedAccessView(true);
		if (srcUav.ptr == 0) return;
		D3D12DescriptorArena *arena = m_Device->GetResourceDescriptorArena();
		if (arena == nullptr) return;
		D3D12DescriptorAllocation alloc = arena->Allocate(1);
		if (!alloc)
		{
			FURYE << "D3D12 ClearStorageBuffer rejected: descriptor arena exhausted";
			return;
		}
		m_Device->GetNativeDevice()->CopyDescriptorsSimple(1, alloc.Cpu, srcUav,
			D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		ID3D12DescriptorHeap *resourceHeap = arena->GetCurrentHeap();
		ID3D12DescriptorHeap *samplerHeap = m_Device->GetSamplerDescriptorArena() != nullptr
			? m_Device->GetSamplerDescriptorArena()->GetCurrentHeap() : nullptr;
		Retain(buffer);
		m_Device->RecordResourceCommands(
			[native, alloc, srcUav, resourceHeap, samplerHeap, value](ID3D12GraphicsCommandList *commands) {
				ID3D12DescriptorHeap *heaps[2] = { resourceHeap, samplerHeap };
				commands->SetDescriptorHeaps(samplerHeap != nullptr ? 2 : 1, heaps);
				const D3D12_RESOURCE_STATES previous = native->GetState();
				native->Transition(commands, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
				const UINT values[4] = { value, value, value, value };
				commands->ClearUnorderedAccessViewUint(alloc.Gpu, srcUav, native->Get(), values, 0, nullptr);
				native->UavBarrier(commands);
				native->Transition(commands, previous);
			});
	}

	RHIUniformHandle D3D12CommandList::ResolveUniform(const std::string &name)
	{
		return m_CurrentModule != nullptr ? m_CurrentModule->ResolveUniform(name) : -1;
	}

	void D3D12CommandList::WriteUniform(const std::string &name, const void *data, size_t size)
	{
		if (!m_CurrentModule || data == nullptr || size == 0) return;
		m_Uniforms.Write(name, data, size);
	}

	void D3D12CommandList::WriteUniformAt(RHIUniformHandle handle, const void *data, size_t size)
	{
		if (!m_CurrentModule || data == nullptr || size == 0) return;
		m_Uniforms.Write(handle, data, size);
	}

	void D3D12CommandList::SetUniformFloat(const std::string &name, float v0) { WriteUniform(name, &v0, 4); }
	void D3D12CommandList::SetUniformFloat(const std::string &name, float v0, float v1) { const float v[2] = { v0, v1 }; WriteUniform(name, v, sizeof(v)); }
	void D3D12CommandList::SetUniformFloat(const std::string &name, float v0, float v1, float v2) { const float v[3] = { v0, v1, v2 }; WriteUniform(name, v, sizeof(v)); }
	void D3D12CommandList::SetUniformFloat(const std::string &name, float v0, float v1, float v2, float v3) { const float v[4] = { v0, v1, v2, v3 }; WriteUniform(name, v, sizeof(v)); }

	void D3D12CommandList::SetUniformFloatArray(const std::string &name, int size, int count, const float *value)
	{
		if (size <= 0 || count <= 0 || value == nullptr) return;
		WriteUniform(name, value, static_cast<size_t>(size) * count * sizeof(float));
	}

	void D3D12CommandList::SetUniformInt(const std::string &name, int v0) { WriteUniform(name, &v0, 4); }
	void D3D12CommandList::SetUniformInt(const std::string &name, int v0, int v1) { const int v[2] = { v0, v1 }; WriteUniform(name, v, sizeof(v)); }
	void D3D12CommandList::SetUniformInt(const std::string &name, int v0, int v1, int v2) { const int v[3] = { v0, v1, v2 }; WriteUniform(name, v, sizeof(v)); }
	void D3D12CommandList::SetUniformInt(const std::string &name, int v0, int v1, int v2, int v3) { const int v[4] = { v0, v1, v2, v3 }; WriteUniform(name, v, sizeof(v)); }

	void D3D12CommandList::SetUniformIntArray(const std::string &name, int size, int count, const int *value)
	{
		if (size <= 0 || count <= 0 || value == nullptr) return;
		WriteUniform(name, value, static_cast<size_t>(size) * count * sizeof(int));
	}

	void D3D12CommandList::SetUniformUInt(const std::string &name, unsigned int v0) { WriteUniform(name, &v0, 4); }
	void D3D12CommandList::SetUniformMatrix(const std::string &name, const Matrix4 &matrix) { WriteUniform(name, matrix.Raw, 64); }
	void D3D12CommandList::SetUniformMatrix(const std::string &name, const float *raw) { WriteUniform(name, raw, 64); }

	void D3D12CommandList::SetUniformMatrices(const std::string &name, int count, const float *raw)
	{
		if (count <= 0 || raw == nullptr) return;
		WriteUniform(name, raw, static_cast<size_t>(count) * 64);
	}

	void D3D12CommandList::SetUniformFloatAt(RHIUniformHandle handle, float x) { WriteUniformAt(handle, &x, 4); }
	void D3D12CommandList::SetUniformFloatAt(RHIUniformHandle handle, float x, float y) { const float v[2] = { x, y }; WriteUniformAt(handle, v, sizeof(v)); }
	void D3D12CommandList::SetUniformFloatAt(RHIUniformHandle handle, float x, float y, float z) { const float v[3] = { x, y, z }; WriteUniformAt(handle, v, sizeof(v)); }
	void D3D12CommandList::SetUniformFloatAt(RHIUniformHandle handle, float x, float y, float z, float w) { const float v[4] = { x, y, z, w }; WriteUniformAt(handle, v, sizeof(v)); }
	void D3D12CommandList::SetUniformIntAt(RHIUniformHandle handle, int x) { WriteUniformAt(handle, &x, 4); }
	void D3D12CommandList::SetUniformMatrixAt(RHIUniformHandle handle, const float *raw) { WriteUniformAt(handle, raw, 64); }

	void D3D12CommandList::SetUniformMatricesAt(RHIUniformHandle handle, int count, const float *raw)
	{
		if (count <= 0 || raw == nullptr) return;
		WriteUniformAt(handle, raw, static_cast<size_t>(count) * 64);
	}

	void D3D12CommandList::SetTexture(const std::string &name, const RHITextureRef &texture)
	{
		m_Textures[name] = texture != nullptr ? std::static_pointer_cast<D3D12Texture>(texture) : nullptr;
		Retain(texture);
	}

	int D3D12CommandList::SetTextureAt(RHIUniformHandle handle, const RHITextureRef &texture)
	{
		if (m_CurrentModule != nullptr)
		{
			const D3D12UniformInfo *info = m_CurrentModule->GetUniformInfo(handle);
			if (info != nullptr && info->kind == D3D12UniformKind::Texture)
			{
				const auto &resources = m_CurrentModule->GetSidecar().resources;
				for (const auto &loc : info->locations)
					if (loc.resourceIndex < resources.size())
						SetTexture(resources[loc.resourceIndex].name, texture);
			}
		}
		++m_TextureCursor;
		return m_TextureCursor;
	}

	void D3D12CommandList::SetTextureUnitCursor(int unitOffset)
	{
		m_TextureCursor = std::max(0, unitOffset);
	}

	void D3D12CommandList::BindTextureUnit(const RHITextureRef &texture)
	{
		if (m_CurrentModule != nullptr)
		{
			const auto &resources = m_CurrentModule->GetSidecar().resources;
			bool bound = false;
			for (const auto &r : resources)
			{
				if (r.ns == 't' && r.inputType == kSitTexture
					&& static_cast<int>(r.bindPoint) == m_TextureCursor)
				{
					m_Textures[r.name] = texture != nullptr ? std::static_pointer_cast<D3D12Texture>(texture) : nullptr;
					bound = true;
				}
			}
			if (!bound)
			{
				int ordinal = 0;
				for (const auto &r : resources)
				{
					if (r.ns != 't' || r.inputType != kSitTexture) continue;
					if (ordinal == m_TextureCursor)
					{
						m_Textures[r.name] = texture != nullptr ? std::static_pointer_cast<D3D12Texture>(texture) : nullptr;
						break;
					}
					++ordinal;
				}
			}
		}
		Retain(texture);
		++m_TextureCursor;
	}

	D3D12TextureRef D3D12CommandList::ResolveTexture(const std::string &name, unsigned int element) const
	{
		auto indexed = m_Textures.find(name + "[" + std::to_string(element) + "]");
		if (indexed != m_Textures.end()) return indexed->second;
		auto found = m_Textures.find(name);
		return found != m_Textures.end() ? found->second : nullptr;
	}

	D3D12TextureRef D3D12CommandList::ResolveFallbackTexture(uint32_t srvDimension)
	{
		if (m_Device == nullptr) return nullptr;
		D3D12TextureRef texture = m_Device->GetFallbackTexture(FallbackTypeForDimension(srvDimension));
		if (texture != nullptr) Retain(texture);
		return texture;
	}

	D3D12_CPU_DESCRIPTOR_HANDLE D3D12CommandList::GetComparisonSampler()
	{
		if (m_ComparisonSampler.ptr != 0) return m_ComparisonSampler;
		if (m_Device == nullptr || m_Device->GetNativeDevice() == nullptr) return {};
		D3D12_DESCRIPTOR_HEAP_DESC desc = {};
		desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
		desc.NumDescriptors = 1;
		desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
		if (FAILED(m_Device->GetNativeDevice()->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&m_ComparisonSamplerHeap))))
			return {};
		D3D12_SAMPLER_DESC sampler = {};
		sampler.Filter = D3D12_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
		sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
		sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
		sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
		sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
		sampler.BorderColor[0] = sampler.BorderColor[1] = sampler.BorderColor[2] = sampler.BorderColor[3] = 1.0f;
		sampler.MaxLOD = D3D12_FLOAT32_MAX;
		m_ComparisonSampler = m_ComparisonSamplerHeap->GetCPUDescriptorHandleForHeapStart();
		m_Device->GetNativeDevice()->CreateSampler(&sampler, m_ComparisonSampler);
		return m_ComparisonSampler;
	}

	D3D12Buffer *D3D12CommandList::GetConstantsBuffer()
	{
		if (m_ConstantsBuffer != nullptr) return m_ConstantsBuffer.get();
		if (m_Device == nullptr) return nullptr;
		RHIBufferDesc desc;
		desc.Name = "D3D12CommandList.Constants";
		desc.Type = RHIBufferType::VERTEX;
		desc.Size = 16;
		desc.Stride = 0;
		const float values[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		m_ConstantsBuffer = D3D12Buffer::Create(m_Device, desc, values);
		return m_ConstantsBuffer.get();
	}

	RHIVertexFormat D3D12CommandList::MeshChannelFormat(int components, bool integer)
	{
		if (integer) return RHIVertexFormat::INT4;
		switch (components)
		{
		case 1: return RHIVertexFormat::FLOAT;
		case 2: return RHIVertexFormat::FLOAT2;
		case 4: return RHIVertexFormat::FLOAT4;
		default: return RHIVertexFormat::FLOAT3;
		}
	}

	void D3D12CommandList::BuildMeshLayout(std::vector<RHIVertexAttribute> &out) const
	{
		out.clear();
		if (m_MeshChannelCount > 0)
		{
			for (int i = 0; i < m_MeshChannelCount; ++i)
			{
				const auto &channel = m_MeshChannels[i];
				if (channel.Attrib < 0 && m_CurrentModule->HasSourceVertexInputAliases()) continue;
				RHIVertexAttribute attr;
				attr.Name = channel.Name != nullptr ? channel.Name : "";
				attr.Format = MeshChannelFormat(channel.Components, channel.Integer);
				attr.Location = channel.Attrib >= 0 ? channel.Attrib : i;
				if (!channel.Dirty && channel.Buffer != nullptr)
				{
					attr.Stream = MESH_STREAM_BASE + static_cast<unsigned int>(i);
					attr.Stride = static_cast<unsigned int>(channel.Components * 4);
				}
				else if (channel.Empty)
				{
					attr.Stream = CONSTANTS_STREAM;
					attr.ConstantFill = true;
				}
				else
					continue;
				out.push_back(attr);
			}
		}
		else if (m_CurrentPipeline != nullptr)
			out = m_CurrentPipeline->GetDesc().VertexAttributes;

		if (m_HasInstanceStream && m_InstanceBuffer != nullptr && m_CurrentModule != nullptr)
		{
			for (int row = 0; row < 4; ++row)
			{
				const int location = m_CurrentModule->ResolveAttribLocation(m_InstanceAttrNames[row]);
				if (location < 0) continue;
				RHIVertexAttribute attr;
				attr.Name = m_InstanceAttrNames[row];
				attr.Format = RHIVertexFormat::FLOAT4;
				attr.Location = location;
				attr.Offset = row * 16;
				attr.Stream = INSTANCE_STREAM;
				attr.Stride = 64;
				attr.Divisor = 1;
				out.push_back(attr);
			}
		}
	}

	const std::vector<RHIVertexAttribute> *D3D12CommandList::CurrentVertexLayout()
	{
		if (m_CurrentPipeline == nullptr && m_CurrentModule != nullptr)
		{
			const auto &semantics = m_CurrentModule->GetSidecar().vertexSemantics;
			const bool hasInputs = std::any_of(semantics.begin(), semantics.end(), [](const auto &semantic) {
				return semantic.systemValueType == 0 && !semantic.name.empty()
					&& semantic.name.compare(0, 3, "SV_") != 0;
			});
			if (!hasInputs) return nullptr;
		}
		if (m_MeshChannelCount > 0 || m_HasInstanceStream)
		{
			BuildMeshLayout(m_MeshLayout);
			return &m_MeshLayout;
		}
		if (m_CurrentPipeline != nullptr && !m_CurrentPipeline->GetDesc().VertexAttributes.empty())
			return &m_CurrentPipeline->GetDesc().VertexAttributes;
		if (m_CurrentModule != nullptr && m_VertexStreams[0] != nullptr)
		{
			m_MeshLayout.clear();
			unsigned int offset = 0;
			unsigned int stride = 0;
			for (const auto &s : m_CurrentModule->GetSidecar().vertexSemantics)
			{
				if (s.systemValueType != 0 || s.name.empty() || s.name.compare(0, 3, "SV_") == 0) continue;
				RHIVertexAttribute attr;
				attr.Name = s.name;
				attr.Location = static_cast<int>(s.index);
				attr.Stream = 0;
				attr.Offset = offset;
				attr.Format = FormatFromMask(s.mask);
				offset += VertexFormatBytes(attr.Format);
				m_MeshLayout.push_back(attr);
			}
			if (!m_MeshLayout.empty())
			{
				stride = m_VertexStreams[0]->GetDesc().Stride > 0
					? m_VertexStreams[0]->GetDesc().Stride : offset;
				for (auto &attr : m_MeshLayout) attr.Stride = stride;
				return &m_MeshLayout;
			}
		}
		return nullptr;
	}

	bool D3D12CommandList::FlushRootBindings(bool compute, ID3D12GraphicsCommandList *commands)
	{
		ID3D12Device *device = m_Device != nullptr ? m_Device->GetNativeDevice() : nullptr;
		if (device == nullptr || commands == nullptr || m_CurrentModule == nullptr) return false;
		ID3D12RootSignature *rootSig = m_CurrentModule->GetRootSignature();
		if (rootSig == nullptr) return false;

		D3D12UploadArena *uploadArena = m_Device->GetUploadArena();
		D3D12DescriptorArena *csuArena = m_Device->GetResourceDescriptorArena();
		D3D12DescriptorArena *sampArena = m_Device->GetSamplerDescriptorArena();
		if (uploadArena == nullptr || csuArena == nullptr || sampArena == nullptr) return false;

		const auto uploads = m_Uniforms.Upload(*uploadArena);
		const auto &layout = m_CurrentModule->GetRootLayout();
		const size_t paramCount = layout.parameters.size();
		for (size_t pi = 0; pi < paramCount; ++pi)
		{
			if (layout.parameters[pi].type != D3D12_SIDECAR_ROOT_PARAM_CBV) continue;
			bool bound = false;
			for (const auto &upload : uploads)
				if (upload.RootParameterIndex == static_cast<int32_t>(pi))
				{
					bound = true;
					break;
				}
			if (!bound)
			{
				LogRejectionThrottled("D3D12 draw/dispatch rejected: globals CBV upload missing or upload arena exhausted");
				return false;
			}
		}

		bool hasDescriptorTables = false;
		for (const auto &p : layout.parameters)
			if (p.type == D3D12_SIDECAR_ROOT_PARAM_TABLE && !p.ranges.empty())
			{
				hasDescriptorTables = true;
				break;
			}
		if (!hasDescriptorTables)
		{
			if (compute)
			{
				if (m_BoundComputeRootSignature != rootSig)
				{
					commands->SetComputeRootSignature(rootSig);
					m_BoundComputeRootSignature = rootSig;
				}
			}
			else if (m_BoundGraphicsRootSignature != rootSig)
			{
				commands->SetGraphicsRootSignature(rootSig);
				m_BoundGraphicsRootSignature = rootSig;
			}
			for (const auto &upload : uploads)
			{
				if (upload.RootParameterIndex < 0) continue;
				if (compute)
					commands->SetComputeRootConstantBufferView(static_cast<UINT>(upload.RootParameterIndex), upload.Gpu);
				else
					commands->SetGraphicsRootConstantBufferView(static_cast<UINT>(upload.RootParameterIndex), upload.Gpu);
			}
			return true;
		}

		std::vector<uint32_t> csuBase(paramCount, 0), sampBase(paramCount, 0), tableCount(paramCount, 0);
		uint32_t csuTotal = 0, sampTotal = 0;
		for (size_t pi = 0; pi < paramCount; ++pi)
		{
			const auto &p = layout.parameters[pi];
			if (p.type != D3D12_SIDECAR_ROOT_PARAM_TABLE || p.ranges.empty()) continue;
			uint32_t count = 0;
			for (const auto &r : p.ranges) count += r.numDescriptors;
			if (count == 0) continue;
			tableCount[pi] = count;
			if (p.ranges[0].rangeType == D3D12_SIDECAR_RANGE_SAMPLER)
			{
				sampBase[pi] = sampTotal;
				sampTotal += count;
			}
			else
			{
				csuBase[pi] = csuTotal;
				csuTotal += count;
			}
		}

		D3D12DescriptorAllocation csuAlloc, sampAlloc;
		if (csuTotal > 0)
		{
			csuAlloc = csuArena->Allocate(csuTotal);
			if (!csuAlloc)
			{
				LogRejectionThrottled("D3D12 draw/dispatch rejected: CBV/SRV/UAV descriptor arena exhausted");
				return false;
			}
		}
		if (sampTotal > 0)
		{
			sampAlloc = sampArena->Allocate(sampTotal);
			if (!sampAlloc)
			{
				LogRejectionThrottled("D3D12 draw/dispatch rejected: sampler descriptor arena exhausted");
				return false;
			}
		}

		const uint32_t csuStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		const uint32_t sampStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);

		if (m_DummyBuffer == nullptr || m_DummySrvBuffer == nullptr)
		{
			LogRejectionThrottled("D3D12 draw/dispatch rejected: missing fallback buffer resources");
			return false;
		}
		m_DummyBuffer->Transition(commands, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		m_DummySrvBuffer->Transition(commands, kShaderReadState | D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);

		D3D12TextureRef fallback2D = ResolveFallbackTexture(D3D12_SRV_DIMENSION_TEXTURE2D);
		const D3D12_CPU_DESCRIPTOR_HANDLE fallbackSrv = fallback2D != nullptr
			? fallback2D->GetShaderResourceView(-1, -1) : m_DummySrvBuffer->GetShaderResourceView(true);
		const D3D12_CPU_DESCRIPTOR_HANDLE fallbackSampler = fallback2D != nullptr
			? fallback2D->GetSamplerDescriptor() : D3D12_CPU_DESCRIPTOR_HANDLE{};
		const D3D12_CPU_DESCRIPTOR_HANDLE dummyUav = m_DummyBuffer->GetUnorderedAccessView(true);
		const D3D12_CPU_DESCRIPTOR_HANDLE dummySrv = m_DummySrvBuffer->GetShaderResourceView(true);
		const D3D12_CPU_DESCRIPTOR_HANDLE dummyCbv = m_DummySrvBuffer->GetConstantBufferView();
		if (fallbackSrv.ptr == 0 || dummyUav.ptr == 0 || dummySrv.ptr == 0 || dummyCbv.ptr == 0
			|| (sampTotal > 0 && fallbackSampler.ptr == 0))
		{
			LogRejectionThrottled("D3D12 draw/dispatch rejected: missing fallback descriptor handles");
			return false;
		}
		if (fallback2D != nullptr && !IsCurrentAttachment(fallback2D.get()))
			fallback2D->TransitionAll(commands, kShaderReadState);

		auto dstCsu = [&](uint32_t index) { return OffsetCpu(csuAlloc.Cpu, csuStride, index); };
		auto dstSamp = [&](uint32_t index) { return OffsetCpu(sampAlloc.Cpu, sampStride, index); };

		for (size_t pi = 0; pi < paramCount; ++pi)
		{
			const auto &p = layout.parameters[pi];
			if (p.type != D3D12_SIDECAR_ROOT_PARAM_TABLE || tableCount[pi] == 0) continue;
			const bool isSamplerTable = p.ranges[0].rangeType == D3D12_SIDECAR_RANGE_SAMPLER;
			for (const auto &range : p.ranges)
			{
				const bool isSampler = range.rangeType == D3D12_SIDECAR_RANGE_SAMPLER;
				const uint32_t tableBase = isSamplerTable ? sampBase[pi] : csuBase[pi];
				const uint32_t rangeBase = tableBase + range.offsetInDescriptorsFromTableStart;
				for (uint32_t k = 0; k < range.numDescriptors; ++k)
				{
					if (isSampler)
					{
						device->CopyDescriptorsSimple(1, dstSamp(rangeBase + k), fallbackSampler,
							D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
					}
					else
					{
						D3D12_CPU_DESCRIPTOR_HANDLE src = fallbackSrv;
						if (range.rangeType == D3D12_SIDECAR_RANGE_UAV) src = dummyUav;
						else if (range.rangeType == D3D12_SIDECAR_RANGE_CBV) src = dummyCbv;
						else if (range.rangeType == D3D12_SIDECAR_RANGE_SRV) src = dummySrv;
						device->CopyDescriptorsSimple(1, dstCsu(rangeBase + k), src,
							D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
					}
				}
			}
		}

		const auto &resources = m_CurrentModule->GetSidecar().resources;
		const auto &pairs = m_CurrentModule->GetSidecar().samplerPairs;
		for (size_t ri = 0; ri < resources.size(); ++ri)
		{
			const auto &r = resources[ri];
			const D3D12ResourceBinding &rb = m_CurrentModule->GetResourceBinding(ri);
			if (rb.rootParameterIndex < 0 || rb.isRootCbv || rb.isRootConstants) continue;
			const size_t pi = static_cast<size_t>(rb.rootParameterIndex);
			if (pi >= paramCount || layout.parameters[pi].type != D3D12_SIDECAR_ROOT_PARAM_TABLE
				|| tableCount[pi] == 0)
				continue;
			const uint32_t descriptorCount = rb.descriptorCount;
			if (descriptorCount == 0) continue;
			const uint32_t tableBase = (r.ns == 's') ? sampBase[pi] : csuBase[pi];
			if (rb.descriptorOffset >= tableCount[pi]
				|| descriptorCount > tableCount[pi] - rb.descriptorOffset)
				continue;
			const uint32_t startIndex = tableBase + rb.descriptorOffset;

			if (r.ns == 't')
			{
				if (r.inputType == kSitTexture)
				{
					for (uint32_t e = 0; e < descriptorCount; ++e)
					{
						D3D12TextureRef texture = ResolveTexture(r.name, e);
						D3D12_CPU_DESCRIPTOR_HANDLE srv = {};
						if (texture != nullptr && texture->Get() != nullptr)
						{
							if (!IsCurrentAttachment(texture.get()))
								texture->TransitionAll(commands, kShaderReadState);
							srv = texture->GetShaderResourceView(-1, -1);
							Retain(texture);
						}
						if (srv.ptr == 0)
						{
							D3D12TextureRef fallback = ResolveFallbackTexture(r.dimension);
							if (fallback != nullptr)
							{
								fallback->TransitionAll(commands, kShaderReadState);
								srv = fallback->GetShaderResourceView(-1, -1);
							}
						}
						if (srv.ptr == 0) srv = fallbackSrv;
						device->CopyDescriptorsSimple(1, dstCsu(startIndex + e), srv,
							D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
					}
				}
				else
				{
					const bool raw = r.inputType == 7;
					D3D12BufferRef buffer = ResolveStorageBuffer(r);
					D3D12_CPU_DESCRIPTOR_HANDLE srv = {};
					if (buffer != nullptr)
					{
						buffer->Transition(commands, kShaderReadState);
						srv = buffer->GetShaderResourceView(raw);
						Retain(buffer);
					}
					else
						LogMissingResourceThrottled("D3D12 storage SRV unbound, using dummy buffer: " + r.name);
					if (srv.ptr == 0) srv = dummySrv;
					for (uint32_t e = 0; e < descriptorCount; ++e)
						device->CopyDescriptorsSimple(1, dstCsu(startIndex + e), srv,
							D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
				}
			}
			else if (r.ns == 'u')
			{
				const bool raw = r.inputType == 8;
				D3D12BufferRef buffer = ResolveStorageBuffer(r);
				D3D12_CPU_DESCRIPTOR_HANDLE uav = {};
				if (buffer != nullptr)
				{
					buffer->Transition(commands, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
					uav = buffer->GetUnorderedAccessView(raw);
					Retain(buffer);
					bool tracked = false;
					for (const auto &entry : m_ActiveUavBuffers)
						if (entry.get() == buffer.get()) { tracked = true; break; }
					if (!tracked) m_ActiveUavBuffers.push_back(buffer);
				}
				else
					LogMissingResourceThrottled("D3D12 storage UAV unbound, using dummy buffer: " + r.name);
				if (uav.ptr == 0) uav = dummyUav;
				for (uint32_t e = 0; e < descriptorCount; ++e)
					device->CopyDescriptorsSimple(1, dstCsu(startIndex + e), uav,
						D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
			}
			else if (r.ns == 'b')
			{
				D3D12BufferRef buffer = ResolveStorageBuffer(r);
				D3D12_CPU_DESCRIPTOR_HANDLE cbv = {};
				if (buffer != nullptr)
				{
					buffer->Transition(commands, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
					cbv = buffer->GetConstantBufferView();
					Retain(buffer);
				}
				if (cbv.ptr == 0) cbv = dummyCbv;
				for (uint32_t e = 0; e < descriptorCount; ++e)
					device->CopyDescriptorsSimple(1, dstCsu(startIndex + e), cbv,
						D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
			}
			else if (r.ns == 's')
			{
				for (uint32_t e = 0; e < descriptorCount; ++e)
				{
					const D3D12SidecarSamplerPair *pair = nullptr;
					for (const auto &p : pairs)
						if (!p.samplerless && p.samplerSpace == r.space
							&& p.samplerRegister == r.bindPoint + e
							&& (p.stageVisibility & r.stageVisibility) != 0)
						{ pair = &p; break; }
					if (pair == nullptr)
						for (const auto &p : pairs)
							if (!p.samplerless && p.samplerName == r.name)
							{ pair = &p; break; }

					const bool comparison = r.comparison || (pair != nullptr && pair->comparison);
					D3D12TextureRef texture;
					if (pair != nullptr) texture = ResolveTexture(pair->textureName, e);
					if (texture == nullptr) texture = ResolveTexture(r.name, e);
					D3D12_CPU_DESCRIPTOR_HANDLE samplerHandle = {};
					if (texture != nullptr && (!comparison || texture->GetDesc().Sampler.ShadowCompare))
						samplerHandle = texture->GetSamplerDescriptor();
					if (samplerHandle.ptr == 0 && comparison) samplerHandle = GetComparisonSampler();
					if (samplerHandle.ptr == 0 && texture != nullptr)
						samplerHandle = texture->GetSamplerDescriptor();
					if (samplerHandle.ptr == 0) samplerHandle = fallbackSampler;
					if (samplerHandle.ptr != 0)
						device->CopyDescriptorsSimple(1, dstSamp(startIndex + e), samplerHandle,
							D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
				}
			}
		}

		if (compute)
		{
			if (m_BoundComputeRootSignature != rootSig)
			{
				commands->SetComputeRootSignature(rootSig);
				m_BoundComputeRootSignature = rootSig;
			}
		}
		else if (m_BoundGraphicsRootSignature != rootSig)
		{
			commands->SetGraphicsRootSignature(rootSig);
			m_BoundGraphicsRootSignature = rootSig;
		}

		ID3D12DescriptorHeap *heaps[2] = { csuTotal > 0 ? csuArena->GetCurrentHeap() : nullptr,
			sampTotal > 0 ? sampArena->GetCurrentHeap() : nullptr };
		ID3D12DescriptorHeap *validHeaps[2] = {};
		UINT heapCount = 0;
		for (ID3D12DescriptorHeap *heap : heaps)
			if (heap != nullptr) validHeaps[heapCount++] = heap;
		if ((csuTotal > 0 && csuArena->GetCurrentHeap() == nullptr)
			|| (sampTotal > 0 && sampArena->GetCurrentHeap() == nullptr))
			return false;
		if (heapCount > 0) commands->SetDescriptorHeaps(heapCount, validHeaps);

		for (const auto &upload : uploads)
		{
			if (upload.RootParameterIndex < 0) continue;
			if (compute)
				commands->SetComputeRootConstantBufferView(static_cast<UINT>(upload.RootParameterIndex), upload.Gpu);
			else
				commands->SetGraphicsRootConstantBufferView(static_cast<UINT>(upload.RootParameterIndex), upload.Gpu);
		}

		for (size_t pi = 0; pi < paramCount; ++pi)
		{
			const auto &p = layout.parameters[pi];
			if (p.type != D3D12_SIDECAR_ROOT_PARAM_TABLE || tableCount[pi] == 0) continue;
			const bool isSamplerTable = p.ranges[0].rangeType == D3D12_SIDECAR_RANGE_SAMPLER;
			const D3D12_GPU_DESCRIPTOR_HANDLE gpuStart = isSamplerTable
				? OffsetGpu(sampAlloc.Gpu, sampStride, sampBase[pi])
				: OffsetGpu(csuAlloc.Gpu, csuStride, csuBase[pi]);
			if (compute) commands->SetComputeRootDescriptorTable(static_cast<UINT>(pi), gpuStart);
			else commands->SetGraphicsRootDescriptorTable(static_cast<UINT>(pi), gpuStart);
		}
		return true;
	}

	bool D3D12CommandList::FlushGraphics(ID3D12PipelineState **outPso)
	{
		if (outPso != nullptr) *outPso = nullptr;
		ID3D12GraphicsCommandList *commands = m_Device != nullptr ? m_Device->GetNativeCommandList() : nullptr;
		if (commands == nullptr || m_CurrentModule == nullptr || !m_CurrentModule->IsValid()
			|| m_CurrentModule->IsCompute() || m_CurrentModule->GetRootSignature() == nullptr)
		{
			LogRejectionThrottled("D3D12 draw rejected: invalid or compute-only shader module bound");
			return false;
		}
		if (!m_Backbuffer && m_Targets == nullptr)
		{
			LogRejectionThrottled("D3D12 draw rejected: no active render target or backbuffer");
			return false;
		}
		BindTargetViews();
		if (m_Targets != nullptr && m_Targets->HasDepth()
			&& m_Targets->GetAttachmentView(m_Targets->GetColorCount()).ptr == 0)
		{
			LogRejectionThrottled("D3D12 draw rejected: depth attachment view is unavailable");
			return false;
		}

		const std::vector<RHIVertexAttribute> *layout = CurrentVertexLayout();
		m_State.VertexAttributes.clear();
		m_State.OverrideVertexAttributes = layout != nullptr;
		if (m_State.OverrideVertexAttributes) m_State.VertexAttributes = *layout;

		std::string error;
		Microsoft::WRL::ComPtr<ID3D12PipelineState> modulePso;
		ID3D12PipelineState *pso = nullptr;
		if (m_CurrentPipeline != nullptr)
			pso = m_CurrentPipeline->GetNativePso(m_PipelineCache, m_State, &error);
		else
		{
			modulePso = m_PipelineCache.GetOrCreateGraphics(m_CurrentModule, m_DefaultGraphicsDesc, m_State, &error);
			pso = modulePso.Get();
		}
		if (pso == nullptr)
		{
			FURYE << "D3D12 draw rejected: graphics PSO creation failed: " << error;
			return false;
		}

		if (m_BoundGraphicsPso != pso)
		{
			commands->SetPipelineState(pso);
			m_BoundGraphicsPso = pso;
		}
		if (outPso != nullptr) *outPso = pso;
		const D3D_PRIMITIVE_TOPOLOGY topology = D3D12GraphicsPipeline::NativeTopology(m_State.Primitive);
		if (m_BoundTopology != topology)
		{
			commands->IASetPrimitiveTopology(topology);
			m_BoundTopology = topology;
		}

		if (layout != nullptr)
		{
			uint32_t boundMask = 0;
			for (const auto &attr : *layout)
			{
				const unsigned int slot = attr.Stream;
				if (slot >= MAX_VERTEX_STREAMS || (boundMask & (1u << slot)) != 0) continue;
				D3D12Buffer *buffer = nullptr;
				if (attr.ConstantFill || slot == CONSTANTS_STREAM)
					buffer = GetConstantsBuffer();
				else if (slot >= MESH_STREAM_BASE && slot < MESH_STREAM_BASE + m_MeshChannelCount)
					buffer = std::static_pointer_cast<D3D12Buffer>(m_MeshChannels[slot - MESH_STREAM_BASE].Buffer).get();
				else if (slot == INSTANCE_STREAM && m_HasInstanceStream)
					buffer = m_InstanceBuffer.get();
				else
					buffer = m_VertexStreams[slot].get();

				if (buffer == nullptr || buffer->Get() == nullptr)
				{
					LogRejectionThrottled("D3D12 draw rejected: missing vertex buffer for input slot "
						+ std::to_string(slot));
					return false;
				}
				D3D12_VERTEX_BUFFER_VIEW view = buffer->GetVertexBufferView();
				if (attr.ConstantFill) view.StrideInBytes = 0;
				else if (attr.Stride > 0) view.StrideInBytes = attr.Stride;
				buffer->Transition(commands, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
				commands->IASetVertexBuffers(slot, 1, &view);
				boundMask |= 1u << slot;
			}
		}

		if (!FlushRootBindings(false, commands)) return false;
		Retain(m_CurrentModule);
		Retain(m_CurrentPipeline);
		return true;
	}

	void D3D12CommandList::RecordActiveUavBarriers()
	{
		ID3D12GraphicsCommandList *commands = m_Device != nullptr ? m_Device->GetNativeCommandList() : nullptr;
		if (commands != nullptr)
			for (const auto &buffer : m_ActiveUavBuffers)
				if (buffer != nullptr) buffer->UavBarrier(commands);
		m_ActiveUavBuffers.clear();
	}

	void D3D12CommandList::DrawLoopClosureNonIndexed(unsigned int firstVertex,
		unsigned int vertexCount, unsigned int instanceCount)
	{
		if (m_Device == nullptr || m_Device->GetNativeDevice() == nullptr) return;
		ID3D12GraphicsCommandList *commands = m_Device->GetNativeCommandList();
		if (commands == nullptr) return;
		const UINT indices[2] = { firstVertex + vertexCount - 1, firstVertex };
		D3D12UploadArena *arena = m_Device->GetUploadArena();
		const D3D12UploadAllocation upload = arena != nullptr ? arena->Allocate(sizeof(indices), 16) : D3D12UploadAllocation{};
		if (!upload) return;
		std::memcpy(upload.Cpu, indices, sizeof(indices));
		D3D12_INDEX_BUFFER_VIEW ibv = {};
		ibv.BufferLocation = upload.Gpu;
		ibv.SizeInBytes = static_cast<UINT>(sizeof(indices));
		ibv.Format = DXGI_FORMAT_R32_UINT;
		commands->IASetIndexBuffer(&ibv);
		commands->DrawIndexedInstanced(2, instanceCount, 0, 0, 0);
	}

	void D3D12CommandList::DrawLoopClosureIndexed(unsigned int instanceCount,
		unsigned int firstIndex, unsigned int indexCount, int vertexOffset)
	{
		if (m_Device == nullptr || m_Device->GetNativeDevice() == nullptr || m_IndexBuffer == nullptr)
			return;
		ID3D12GraphicsCommandList *commands = m_Device->GetNativeCommandList();
		if (commands == nullptr) return;
		if (!m_LoopClosureIndex)
		{
			D3D12_HEAP_PROPERTIES heap = {};
			heap.Type = D3D12_HEAP_TYPE_DEFAULT;
			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = 16;
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.SampleDesc.Count = 1;
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			if (FAILED(m_Device->GetNativeDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_LoopClosureIndex))))
				return;
			m_LoopClosureIndexState = D3D12_RESOURCE_STATE_COPY_DEST;
		}
		const UINT elementSize = m_IndexBuffer->GetDesc().Index32 ? 4u : 2u;
		m_IndexBuffer->Transition(commands, D3D12_RESOURCE_STATE_COPY_SOURCE);
		TransitionRawBuffer(commands, m_LoopClosureIndex.Get(), m_LoopClosureIndexState,
			D3D12_RESOURCE_STATE_COPY_DEST);
		commands->CopyBufferRegion(m_LoopClosureIndex.Get(), 0, m_IndexBuffer->Get(),
			(static_cast<UINT64>(firstIndex) + indexCount - 1) * elementSize, elementSize);
		commands->CopyBufferRegion(m_LoopClosureIndex.Get(), elementSize, m_IndexBuffer->Get(),
			static_cast<UINT64>(firstIndex) * elementSize, elementSize);
		m_IndexBuffer->Transition(commands, D3D12_RESOURCE_STATE_INDEX_BUFFER);
		TransitionRawBuffer(commands, m_LoopClosureIndex.Get(), m_LoopClosureIndexState,
			D3D12_RESOURCE_STATE_INDEX_BUFFER);

		D3D12_INDEX_BUFFER_VIEW ibv = {};
		ibv.BufferLocation = m_LoopClosureIndex->GetGPUVirtualAddress();
		ibv.SizeInBytes = 16;
		ibv.Format = m_IndexBuffer->GetDesc().Index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
		commands->IASetIndexBuffer(&ibv);
		commands->DrawIndexedInstanced(2, instanceCount, 0, vertexOffset, 0);
	}

	void D3D12CommandList::Draw(unsigned int vertexCount, unsigned int firstVertex)
	{
		DrawInstanced(vertexCount, 1, firstVertex);
	}

	void D3D12CommandList::DrawInstanced(unsigned int vertexCount, unsigned int instanceCount, unsigned int firstVertex)
	{
		if (vertexCount == 0 || instanceCount == 0) return;
		if (!FlushGraphics()) return;
		ID3D12GraphicsCommandList *commands = m_Device->GetNativeCommandList();
		commands->DrawInstanced(vertexCount, instanceCount, firstVertex, 0);
		if (m_State.Primitive == RHIPrimitiveMode::LINE_LOOP && vertexCount >= 2)
			DrawLoopClosureNonIndexed(firstVertex, vertexCount, instanceCount);
		RecordActiveUavBarriers();
		RenderMetrics::RecordDraw(vertexCount, instanceCount, m_State.Primitive);
	}

	void D3D12CommandList::DrawIndexed(unsigned int indexCount, unsigned int firstIndex, int vertexOffset)
	{
		DrawIndexedInstanced(indexCount, 1, firstIndex, vertexOffset);
	}

	void D3D12CommandList::DrawIndexedInstanced(unsigned int indexCount, unsigned int instanceCount,
		unsigned int firstIndex, int vertexOffset)
	{
		if (indexCount == 0 || instanceCount == 0) return;
		if (m_IndexBuffer == nullptr || m_IndexBuffer->Get() == nullptr)
		{
			std::string message = "D3D12 indexed draw rejected: index buffer is not bound";
			if (m_CurrentModule != nullptr) message += " shader=" + m_CurrentModule->GetName();
			LogRejectionThrottled(message);
			return;
		}
		if (!FlushGraphics()) return;
		ID3D12GraphicsCommandList *commands = m_Device->GetNativeCommandList();
		m_IndexBuffer->Transition(commands, D3D12_RESOURCE_STATE_INDEX_BUFFER);
		D3D12_INDEX_BUFFER_VIEW ibv = m_IndexBuffer->GetIndexBufferView();
		const UINT64 elementSize = m_IndexBuffer->GetDesc().Index32 ? 4ull : 2ull;
		const UINT64 requiredBytes = (static_cast<UINT64>(firstIndex) + indexCount) * elementSize;
		if (requiredBytes > ibv.SizeInBytes)
		{
			LogRejectionThrottled("D3D12 indexed draw rejected: index range exceeds index buffer size");
			return;
		}
		commands->IASetIndexBuffer(&ibv);
		commands->DrawIndexedInstanced(indexCount, instanceCount, firstIndex, vertexOffset, 0);
		if (m_State.Primitive == RHIPrimitiveMode::LINE_LOOP && indexCount >= 2)
			DrawLoopClosureIndexed(instanceCount, firstIndex, indexCount, vertexOffset);
		RecordActiveUavBarriers();
		RenderMetrics::RecordDraw(indexCount, instanceCount, m_State.Primitive);
	}

	bool D3D12CommandList::CopyBuffer(const RHIBufferRef &src, const RHIBufferRef &dst,
		size_t srcOffset, size_t dstOffset, size_t size)
	{
		auto source = src != nullptr ? std::static_pointer_cast<D3D12Buffer>(src) : nullptr;
		auto target = dst != nullptr ? std::static_pointer_cast<D3D12Buffer>(dst) : nullptr;
		if (m_Device == nullptr || source == nullptr || target == nullptr
			|| source->Get() == nullptr || target->Get() == nullptr || size == 0)
			return false;
		if (srcOffset > source->GetCapacity() || size > source->GetCapacity() - srcOffset
			|| dstOffset > target->GetCapacity() || size > target->GetCapacity() - dstOffset)
			return false;
		if (source.get() == target.get() && srcOffset < dstOffset + size && dstOffset < srcOffset + size)
			return false;
		Retain(src);
		Retain(dst);
		return m_Device->RecordResourceCommands(
			[source, target, srcOffset, dstOffset, size](ID3D12GraphicsCommandList *commands) {
				const D3D12_RESOURCE_STATES prevSrc = source->GetState();
				const D3D12_RESOURCE_STATES prevDst = target->GetState();
				source->Transition(commands, D3D12_RESOURCE_STATE_COPY_SOURCE);
				target->Transition(commands, D3D12_RESOURCE_STATE_COPY_DEST);
				commands->CopyBufferRegion(target->Get(), dstOffset, source->Get(), srcOffset, size);
				source->Transition(commands, prevSrc);
				target->Transition(commands, prevDst);
			});
	}

	bool D3D12CommandList::PrepareIndirectBatch(const RHIIndirectBatchRef &batch)
	{
		if (m_Device == nullptr || batch == nullptr) return false;
		auto *indirect = m_Device->GetIndirectContext();
		if (indirect == nullptr) return false;
		std::string error;
		if (!indirect->IsReady() && !indirect->Initialize("", &error)) return false;
		if (!indirect->Prepare(batch, nullptr, &error)) return false;
		m_BoundComputeRootSignature = nullptr;
		Retain(batch);
		return true;
	}

	bool D3D12CommandList::DrawIndexedIndirect(const RHIIndirectBatchRef &batch)
	{
		if (m_Device == nullptr || batch == nullptr) return false;
		auto *indirect = m_Device->GetIndirectContext();
		if (indirect == nullptr || !indirect->IsReady()) return false;
		const RHIIndirectBatchDesc &desc = batch->GetDesc();
		if (desc.Pipeline == nullptr || desc.IndexBuffer == nullptr || desc.Capacity == 0) return false;

		m_MeshChannelCount = 0;
		m_HasInstanceStream = false;
		SetPipeline(desc.Pipeline);
		SetIndexBuffer(desc.IndexBuffer);
		for (const auto &binding : desc.VertexBuffers)
			SetVertexBuffer(binding.Buffer, binding.Stream);
		for (const auto &binding : desc.StorageBuffers)
		{
			if (binding.Name.empty()) SetStorageBuffer(binding.Binding, binding.Buffer);
			else SetStorageBufferNamed(binding.Name.c_str(), binding.Binding, binding.Buffer);
		}
		for (const auto &binding : desc.Textures)
			SetTexture(binding.Name, binding.Texture);

		ID3D12PipelineState *pso = nullptr;
		if (!FlushGraphics(&pso) || m_IndexBuffer == nullptr || m_IndexBuffer->Get() == nullptr)
			return false;
		ID3D12GraphicsCommandList *commands = m_Device->GetNativeCommandList();
		m_IndexBuffer->Transition(commands, D3D12_RESOURCE_STATE_INDEX_BUFFER);
		const D3D12_INDEX_BUFFER_VIEW ibv = m_IndexBuffer->GetIndexBufferView();
		commands->IASetIndexBuffer(&ibv);
		std::string error;
		if (!indirect->Execute(batch, commands, pso, &error)) return false;
		RecordActiveUavBarriers();
		Retain(batch);
		return true;
	}

	void D3D12CommandList::Dispatch(unsigned int groupsX, unsigned int groupsY, unsigned int groupsZ)
	{
		if (m_Device == nullptr || m_CurrentModule == nullptr || !m_CurrentModule->IsValid()
			|| !m_CurrentModule->IsCompute())
		{
			LogRejectionThrottled("D3D12 dispatch rejected: compute shader module is not bound");
			return;
		}
		ID3D12GraphicsCommandList *commands = m_Device->GetNativeCommandList();
		if (commands == nullptr) return;
		std::string error;
		Microsoft::WRL::ComPtr<ID3D12PipelineState> pso = m_PipelineCache.GetOrCreateCompute(m_CurrentModule, &error);
		if (!pso)
		{
			FURYE << "D3D12 dispatch rejected: compute PSO creation failed: " << error;
			return;
		}
		commands->SetPipelineState(pso.Get());
		if (!FlushRootBindings(true, commands)) return;
		commands->Dispatch(groupsX, groupsY, groupsZ);
		RecordActiveUavBarriers();
		Retain(m_CurrentModule);
	}

	void D3D12CommandList::Barrier()
	{
		Barrier(RHIHazard::STORAGE_WRITE_TO_STORAGE_READ);
	}

	void D3D12CommandList::Barrier(RHIHazard hazard)
	{
		(void)hazard;
		ID3D12GraphicsCommandList *commands = m_Device != nullptr ? m_Device->GetNativeCommandList() : nullptr;
		if (commands == nullptr) return;
		RecordActiveUavBarriers();
		std::unordered_set<D3D12Buffer *> seen;
		auto barrierBuffer = [&](const std::shared_ptr<D3D12Buffer> &buffer) {
			if (buffer != nullptr && buffer->Get() != nullptr && seen.insert(buffer.get()).second)
				buffer->UavBarrier(commands);
		};
		for (const auto &entry : m_StorageBuffers) barrierBuffer(entry.second);
		for (const auto &entry : m_NamedStorageBuffers) barrierBuffer(entry.second);
	}

	void D3D12CommandList::Blit(const RHITextureRef &src, const RHITextureRef &dst,
		int srcWidth, int srcHeight, int dstWidth, int dstHeight, bool linearFilter)
	{
		if (m_Device == nullptr || src == nullptr || dst == nullptr) return;
		auto source = std::static_pointer_cast<D3D12Texture>(src);
		auto target = std::static_pointer_cast<D3D12Texture>(dst);
		if (source == nullptr || target == nullptr || source->Get() == nullptr || target->Get() == nullptr)
			return;
		Retain(src);
		Retain(dst);
		D3D12MipGenerator *generator = m_Device->GetMipGenerator();
		if (generator == nullptr
			|| !generator->Blit(*source, *target, srcWidth, srcHeight, dstWidth, dstHeight, linearFilter))
			FURYW << "D3D12 Blit failed or unsupported for the given textures";
		OnNativeCommandListReset();
	}
}

#endif // FURY_RHI_D3D12
