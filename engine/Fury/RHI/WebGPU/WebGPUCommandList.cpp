#include "Fury/RHI/WebGPU/WebGPUCommandList.h"

#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <sstream>

#include "Fury/Log.h"
#include "Fury/RHI/RHIBackend.h"
#include "Fury/RHI/WebGPU/WebGPUEnumMap.h"

namespace fury
{
	namespace
	{
		WGPUCompareFunction Compare(CompareMode mode)
		{
			switch (mode)
			{
			case CompareMode::LESS: return WGPUCompareFunction_Less;
			case CompareMode::GREATER: return WGPUCompareFunction_Greater;
			case CompareMode::EQUAL: return WGPUCompareFunction_Equal;
			case CompareMode::ALWAYS: return WGPUCompareFunction_Always;
			case CompareMode::LEQUAL: return WGPUCompareFunction_LessEqual;
			case CompareMode::GEQUAL: return WGPUCompareFunction_GreaterEqual;
			case CompareMode::NOTEQUAL: return WGPUCompareFunction_NotEqual;
			}
			return WGPUCompareFunction_Less;
		}

		WGPUPrimitiveTopology Primitive(RHIPrimitiveMode mode)
		{
			switch (mode)
			{
			case RHIPrimitiveMode::TRIANGLES: return WGPUPrimitiveTopology_TriangleList;
			case RHIPrimitiveMode::LINES: return WGPUPrimitiveTopology_LineList;
			case RHIPrimitiveMode::LINE_STRIP:
			case RHIPrimitiveMode::LINE_LOOP: return WGPUPrimitiveTopology_LineStrip;
			}
			return WGPUPrimitiveTopology_TriangleList;
		}

		WGPUCullMode Cull(CullMode mode)
		{
			switch (mode)
			{
			case CullMode::FRONT: return WGPUCullMode_Front;
			case CullMode::BACK: return WGPUCullMode_Back;
			case CullMode::NONE: return WGPUCullMode_None;
			}
			return WGPUCullMode_Back;
		}

		WGPUVertexFormat VertexFormat(const RHIMeshChannelDesc& channel)
		{
			if (channel.ByteNormalized && channel.Components == 4) return WGPUVertexFormat_Unorm8x4;
			if (channel.Integer) return channel.Components == 4 ? WGPUVertexFormat_Sint32x4 : WGPUVertexFormat_Sint32;
			switch (channel.Components)
			{
			case 1: return WGPUVertexFormat_Float32;
			case 2: return WGPUVertexFormat_Float32x2;
			case 3: return WGPUVertexFormat_Float32x3;
			default: return WGPUVertexFormat_Float32x4;
			}
		}

		size_t VertexSize(const RHIMeshChannelDesc& channel)
		{
			return static_cast<size_t>(channel.Components) * (channel.ByteNormalized ? 1 : 4);
		}

		WGPUVertexFormat VertexFormat(RHIVertexFormat format)
		{
			switch (format)
			{
			case RHIVertexFormat::FLOAT: return WGPUVertexFormat_Float32;
			case RHIVertexFormat::FLOAT2: return WGPUVertexFormat_Float32x2;
			case RHIVertexFormat::FLOAT3: return WGPUVertexFormat_Float32x3;
			case RHIVertexFormat::FLOAT4: return WGPUVertexFormat_Float32x4;
			case RHIVertexFormat::INT4: return WGPUVertexFormat_Sint32x4;
			case RHIVertexFormat::UINT4: return WGPUVertexFormat_Uint32x4;
			}
			return WGPUVertexFormat_Float32x3;
		}

		uint64_t VertexSize(RHIVertexFormat format)
		{
			switch (format)
			{
			case RHIVertexFormat::FLOAT: return 4;
			case RHIVertexFormat::FLOAT2: return 8;
			case RHIVertexFormat::FLOAT3: return 12;
			default: return 16;
			}
		}

		bool ColorClear(ClearMode mode)
		{
			return mode == ClearMode::COLOR || mode == ClearMode::COLOR_DEPTH
				|| mode == ClearMode::COLOR_STENCIL || mode == ClearMode::COLOR_DEPTH_STENCIL;
		}

		bool DepthClear(ClearMode mode)
		{
			return mode == ClearMode::DEPTH || mode == ClearMode::COLOR_DEPTH
				|| mode == ClearMode::STENCIL_DEPTH || mode == ClearMode::COLOR_DEPTH_STENCIL;
		}

		bool StencilClear(ClearMode mode)
		{
			return mode == ClearMode::STENCIL || mode == ClearMode::COLOR_STENCIL
				|| mode == ClearMode::STENCIL_DEPTH || mode == ClearMode::COLOR_DEPTH_STENCIL;
		}

		WGPUColor ClearColor(const Color& color)
		{
			return { color.r, color.g, color.b, color.a };
		}

		WGPUBlendState BlendState(BlendMode mode)
		{
			WGPUBlendState out = WGPU_BLEND_STATE_INIT;
			out.color.operation = WGPUBlendOperation_Add;
			out.alpha.operation = WGPUBlendOperation_Add;
			out.color.srcFactor = WGPUBlendFactor_One;
			out.color.dstFactor = WGPUBlendFactor_Zero;
			out.alpha.srcFactor = WGPUBlendFactor_One;
			out.alpha.dstFactor = WGPUBlendFactor_Zero;
			switch (mode)
			{
			case BlendMode::MULTIPLY:
				out.color.srcFactor = WGPUBlendFactor_Dst;
				break;
			case BlendMode::ALPHA:
				out.color.srcFactor = WGPUBlendFactor_SrcAlpha;
				out.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
				break;
			case BlendMode::ADDALPHA:
				out.color.srcFactor = WGPUBlendFactor_SrcAlpha;
				out.color.dstFactor = WGPUBlendFactor_One;
				break;
			case BlendMode::PREMULALPHA:
				out.color.srcFactor = WGPUBlendFactor_One;
				out.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
				break;
			case BlendMode::INVDESTALPHA:
				out.color.srcFactor = WGPUBlendFactor_OneMinusDstAlpha;
				out.color.dstFactor = WGPUBlendFactor_Zero;
				break;
			case BlendMode::SUBTRACT:
				out.color.operation = WGPUBlendOperation_ReverseSubtract;
				break;
			case BlendMode::SUBTRACTALPHA:
				out.color.srcFactor = WGPUBlendFactor_SrcAlpha;
				out.color.dstFactor = WGPUBlendFactor_One;
				out.color.operation = WGPUBlendOperation_ReverseSubtract;
				break;
			default:
				if (mode == BlendMode::ADD) out.color.srcFactor = out.color.dstFactor = WGPUBlendFactor_One;
				break;
			}
			return out;
		}

		bool IsDepthFormat(TextureFormat format)
		{
			return format == TextureFormat::DEPTH16 || format == TextureFormat::DEPTH24
				|| format == TextureFormat::DEPTH32F || format == TextureFormat::DEPTH24_STENCIL8
				|| format == TextureFormat::DEPTH32F_STENCIL8;
		}

		WGPUTextureSampleType SampleType(const WgslBinding& binding)
		{
			if (binding.resourceType == "depth_texture" || binding.resourceType == "depth_multisampled_texture")
				return WGPUTextureSampleType_Depth;
			if (binding.sampledKind == "u32") return WGPUTextureSampleType_Uint;
			if (binding.sampledKind == "i32") return WGPUTextureSampleType_Sint;
			if (binding.sampledKind == "unfilterable") return WGPUTextureSampleType_UnfilterableFloat;
			return WGPUTextureSampleType_Float;
		}

		WGPUTextureViewDimension ViewDimension(const std::string& dimension)
		{
			if (dimension == "1d") return WGPUTextureViewDimension_1D;
			if (dimension == "2d_array") return WGPUTextureViewDimension_2DArray;
			if (dimension == "cube") return WGPUTextureViewDimension_Cube;
			if (dimension == "cube_array") return WGPUTextureViewDimension_CubeArray;
			if (dimension == "3d") return WGPUTextureViewDimension_3D;
			return WGPUTextureViewDimension_2D;
		}

		WGPUSamplerBindingType SamplerType(const WgslBinding& binding)
		{
			if (binding.samplerType == "comparison" || binding.comparison) return WGPUSamplerBindingType_Comparison;
			if (binding.samplerType == "non_filtering") return WGPUSamplerBindingType_NonFiltering;
			return WGPUSamplerBindingType_Filtering;
		}

		std::string BaseResourceName(std::string name)
		{
			const std::string suffix = "_image";
			if (name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
				name.erase(name.size() - suffix.size());
			return name;
		}
	}

	WebGPUCommandList::WebGPUCommandList(webgpu::WgpuContext& context) : m_Context(context)
	{
		const float constant[] = { 0.0f, 0.0f, 0.0f, 1.0f };
		RHIBufferDesc desc;
		desc.Name = "webgpu-constant-attribute";
		desc.Type = RHIBufferType::VERTEX;
		desc.Size = sizeof(constant);
		m_ConstantBuffer = fury::CreateBuffer(context, desc, constant);
		RHITextureDesc fallback;
		fallback.Name = "webgpu-fallback-2d";
		fallback.Width = fallback.Height = 1;
		m_Fallback2D = fury::CreateTexture(context, fallback);
		fallback.Name = "webgpu-fallback-array";
		fallback.Type = TextureType::TEXTURE_2D_ARRAY;
		fallback.Format = TextureFormat::DEPTH24;
		fallback.Depth = 4;
		m_FallbackArray = fury::CreateTexture(context, fallback);
		fallback.Name = "webgpu-fallback-cube";
		fallback.Type = TextureType::TEXTURE_CUBE_MAP;
		fallback.Depth = 6;
		m_FallbackCube = fury::CreateTexture(context, fallback);
		fallback.Name = "webgpu-fallback-3d";
		fallback.Type = TextureType::TEXTURE_3D;
		fallback.Format = TextureFormat::RGBA8;
		fallback.Depth = 1;
		m_Fallback3D = fury::CreateTexture(context, fallback);
	}

	WebGPUCommandList::~WebGPUCommandList()
	{
		if (std::getenv("FURY_WEBGPU_STATS") != nullptr)
			FURYI << "WebGPU cache stats: pipeline_hits=" << m_PipelineHits << " pipeline_creates=" << m_PipelineCreates
				<< " layout_hits=" << m_LayoutHits << " layout_creates=" << m_LayoutCreates
				<< " group_hits=" << m_GroupHits << " group_creates=" << m_GroupCreates
				<< " uniform_writes=" << m_UniformWrites;
		webgpu::WaitForQueue(m_Context);
		for (auto& stage : m_Stages)
		{
			for (auto& [key, group] : stage.Groups) if (group != nullptr) wgpuBindGroupRelease(group);
			if (stage.Arena != nullptr)
			{
				wgpuBufferDestroy(stage.Arena);
				wgpuBufferRelease(stage.Arena);
			}
		}
		for (auto& [key, pipeline] : m_Pipelines) if (pipeline != nullptr) wgpuRenderPipelineRelease(pipeline);
		for (auto& [key, layout] : m_Layouts) if (layout != nullptr) wgpuBindGroupLayoutRelease(layout);
		m_ConstantBuffer.reset();
		m_Fallback2D.reset();
		m_FallbackArray.reset();
		m_FallbackCube.reset();
		m_Fallback3D.reset();
	}

	void WebGPUCommandList::BeginFrame()
	{
		for (auto& stage : m_Stages)
		{
			for (auto& [key, group] : stage.Groups)
				webgpu::DeferRetirement(m_Context, m_Context.SubmittedSerial, [group = group]() { wgpuBindGroupRelease(group); });
			stage.Groups.clear();
			if (stage.Arena != nullptr)
			{
				WGPUBuffer arena = stage.Arena;
				webgpu::DeferRetirement(m_Context, m_Context.SubmittedSerial, [arena]() {
					wgpuBufferDestroy(arena);
					wgpuBufferRelease(arena);
				});
				stage.Arena = nullptr;
			}
			stage.Capacity = stage.Offset = 0;
		}
	}

	void WebGPUCommandList::BeginRenderTargets(const RHIRenderTargetSetRef& targets, ClearMode clear, const Color& clearColor)
	{
		BeginTarget(targets, false, clear, clearColor);
	}

	void WebGPUCommandList::BeginBackbuffer(int width, int height, ClearMode clear, const Color& clearColor)
	{
		(void)width; (void)height;
		BeginTarget(nullptr, true, clear, clearColor);
	}

	void WebGPUCommandList::BeginTarget(const RHIRenderTargetSetRef& targets, bool backbuffer, ClearMode clear, const Color& clearColor)
	{
		EndRenderTargets();
		m_Targets = targets;
		m_Backbuffer = backbuffer;
		m_Offscreen = !backbuffer;
		m_ColorFormats.clear();
		m_DepthFormat = WGPUTextureFormat_Undefined;
		m_HasDepth = false;
		if (backbuffer)
		{
			m_TargetWidth = static_cast<int>(m_Context.ConfiguredWidth);
			m_TargetHeight = static_cast<int>(m_Context.ConfiguredHeight);
			m_ColorFormats.push_back(m_Context.SurfaceFormat);
		}
		else if (targets != nullptr)
		{
			auto* set = static_cast<WebGPURenderTargetSet*>(targets.get());
			for (const auto& attachment : set->GetColors()) GRHIDevice->TrackRenderTarget(attachment.Texture);
			if (set->HasDepth()) GRHIDevice->TrackRenderTarget(set->GetDepth().Texture);
			m_TargetWidth = set->GetWidth();
			m_TargetHeight = set->GetHeight();
			for (const auto& attachment : set->GetColors())
				m_ColorFormats.push_back(WebGPUEnumMap::TextureFormat(attachment.Texture->GetDesc().Format));
			m_HasDepth = set->HasDepth();
			if (m_HasDepth) m_DepthFormat = WebGPUEnumMap::TextureFormat(set->GetDepth().Texture->GetDesc().Format);
		}
		m_ViewportX = m_ViewportY = 0;
		m_ViewportWidth = m_TargetWidth;
		m_ViewportHeight = m_TargetHeight;

		std::vector<WGPURenderPassColorAttachment> colors;
		if (backbuffer)
		{
			WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
			attachment.view = m_Context.OffscreenPresent ? m_Context.LastPresentedView : m_Context.BackbufferView;
			attachment.loadOp = ColorClear(clear) ? WGPULoadOp_Clear : WGPULoadOp_Load;
			attachment.storeOp = WGPUStoreOp_Store;
			attachment.clearValue = ClearColor(clearColor);
			colors.push_back(attachment);
		}
		else if (m_Targets != nullptr)
		{
			for (const auto& source : static_cast<WebGPURenderTargetSet*>(m_Targets.get())->GetColors())
			{
				WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
				attachment.view = source.View;
				attachment.depthSlice = source.Texture->GetDesc().Type == TextureType::TEXTURE_3D
					? static_cast<uint32_t>(std::max(0, source.Layer)) : WGPU_DEPTH_SLICE_UNDEFINED;
				attachment.loadOp = ColorClear(clear) ? WGPULoadOp_Clear : WGPULoadOp_Load;
				attachment.storeOp = WGPUStoreOp_Store;
				attachment.clearValue = ClearColor(clearColor);
				colors.push_back(attachment);
			}
		}
		WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
		WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
		if (m_HasDepth)
		{
			const auto& source = static_cast<WebGPURenderTargetSet*>(m_Targets.get())->GetDepth();
			depth.view = source.View;
			depth.depthLoadOp = DepthClear(clear) ? WGPULoadOp_Clear : WGPULoadOp_Load;
			depth.depthStoreOp = WGPUStoreOp_Store;
			depth.depthClearValue = 1.0f;
			const TextureFormat depthFormat = source.Texture->GetDesc().Format;
			const bool hasStencil = depthFormat == TextureFormat::DEPTH32F_STENCIL8
				|| depthFormat == TextureFormat::DEPTH24_STENCIL8;
			depth.stencilLoadOp = hasStencil
				? (StencilClear(clear) ? WGPULoadOp_Clear : WGPULoadOp_Load) : WGPULoadOp_Undefined;
			depth.stencilStoreOp = hasStencil ? WGPUStoreOp_Store : WGPUStoreOp_Undefined;
			depth.stencilClearValue = 0;
			desc.depthStencilAttachment = &depth;
		}
		desc.colorAttachmentCount = colors.size();
		desc.colorAttachments = colors.data();
		m_Pass = wgpuCommandEncoderBeginRenderPass(m_Context.FrameEncoder, &desc);
		m_PassLayers.clear();
		m_PassDepthLayer = {};
		if (m_Targets != nullptr && !backbuffer)
		{
			auto* set = static_cast<WebGPURenderTargetSet*>(m_Targets.get());
			for (const auto& c : set->GetColors())
				m_PassLayers.push_back({ c.MipLevel, c.Layer, c.CubeFace, c.View });
			if (set->HasDepth())
			{
				const auto& d = set->GetDepth();
				m_PassDepthLayer = { d.MipLevel, d.Layer, d.CubeFace, d.View };
			}
		}
		ApplyViewport();
	}

	void WebGPUCommandList::EnsureTargetLayersCurrent()
	{
		if (m_Pass == nullptr || m_Backbuffer || m_Targets == nullptr) return;
		auto* set = static_cast<WebGPURenderTargetSet*>(m_Targets.get());
		auto same = [](const TargetLayerState& a, const TargetLayerState& b)
		{
			return a.Mip == b.Mip && a.Layer == b.Layer && a.Face == b.Face && a.View == b.View;
		};
		bool changed = m_PassLayers.size() != set->GetColors().size();
		if (!changed)
			for (size_t i = 0; i < m_PassLayers.size(); ++i)
			{
				const auto& c = set->GetColors()[i];
				if (!same(m_PassLayers[i], { c.MipLevel, c.Layer, c.CubeFace, c.View })) { changed = true; break; }
			}
		const auto& d = set->GetDepth();
		const TargetLayerState depthState = m_HasDepth && set->HasDepth()
			? TargetLayerState{ d.MipLevel, d.Layer, d.CubeFace, d.View } : TargetLayerState{};
		if (!same(depthState, m_PassDepthLayer)) changed = true;
		if (!changed) return;
		const RHIRenderTargetSetRef targets = m_Targets;
		const int vx = m_ViewportX, vy = m_ViewportY, vw = m_ViewportWidth, vh = m_ViewportHeight;
		BeginTarget(targets, false, ClearMode::NONE, Color(0, 0, 0, 0));
		m_ViewportX = vx; m_ViewportY = vy; m_ViewportWidth = vw; m_ViewportHeight = vh;
		ApplyViewport();
	}

	void WebGPUCommandList::EndRenderTargets()
	{
		if (m_Pass != nullptr)
		{
			wgpuRenderPassEncoderEnd(m_Pass);
			wgpuRenderPassEncoderRelease(m_Pass);
			m_Pass = nullptr;
		}
	}

	bool WebGPUCommandList::HasDepthAttachment() const
	{
		return m_HasDepth;
	}

	void WebGPUCommandList::ApplyViewport()
	{
		if (m_Pass == nullptr) return;
		const int viewportY = m_Backbuffer ? m_TargetHeight - (m_ViewportY + m_ViewportHeight) : m_ViewportY;
		wgpuRenderPassEncoderSetViewport(m_Pass, static_cast<float>(m_ViewportX), static_cast<float>(viewportY),
			static_cast<float>(m_ViewportWidth), static_cast<float>(m_ViewportHeight), 0.0f, 1.0f);
		if (!m_Scissor)
		{
			wgpuRenderPassEncoderSetScissorRect(m_Pass, 0, 0, static_cast<uint32_t>(m_TargetWidth), static_cast<uint32_t>(m_TargetHeight));
			return;
		}
		const int x = std::max(0, m_ScissorX);
		const int y = std::max(0, m_Backbuffer ? m_TargetHeight - (m_ScissorY + m_ScissorHeight) : m_ScissorY);
		const uint32_t width = static_cast<uint32_t>(std::max(0, std::min(m_ScissorWidth, m_TargetWidth - x)));
		const uint32_t height = static_cast<uint32_t>(std::max(0, std::min(m_ScissorHeight, m_TargetHeight - y)));
		wgpuRenderPassEncoderSetScissorRect(m_Pass, static_cast<uint32_t>(x), static_cast<uint32_t>(y), width, height);
	}

	void WebGPUCommandList::SetViewport(int x, int y, int width, int height)
	{
		m_ViewportX = x; m_ViewportY = y; m_ViewportWidth = width; m_ViewportHeight = height;
		ApplyViewport();
	}

	void WebGPUCommandList::SetScissor(bool enabled, int x, int y, int width, int height)
	{
		m_Scissor = enabled; m_ScissorX = x; m_ScissorY = y; m_ScissorWidth = width; m_ScissorHeight = height;
		ApplyViewport();
	}

	void WebGPUCommandList::Clear(ClearMode mode, const Color& color)
	{
		const int x = m_ViewportX, y = m_ViewportY, width = m_ViewportWidth, height = m_ViewportHeight;
		BeginTarget(m_Targets, m_Backbuffer, mode, color);
		SetViewport(x, y, width, height);
	}

	void WebGPUCommandList::ClearColorUInt(unsigned int value)
	{
		Clear(ClearMode::COLOR, Color(static_cast<float>(value), static_cast<float>(value),
			static_cast<float>(value), static_cast<float>(value)));
	}

	void WebGPUCommandList::SetPipeline(const RHIGraphicsPipelineRef& pipeline)
	{
		m_Pipeline = pipeline;
		if (pipeline == nullptr) return;
		BindShaderModule(pipeline->GetShaders());
		const auto& desc = pipeline->GetDesc();
		m_Blend = desc.Blend;
		for (bool& enabled : m_BlendEnabled) enabled = true;
		m_DepthFunc = desc.DepthFunc;
		m_DepthTest = desc.DepthTest;
		m_DepthWrite = desc.DepthWrite;
		m_Cull = desc.Cull;
		m_ColorWrite = desc.ColorWrite;
		m_Primitive = desc.Primitive;
		m_Fill = desc.Fill;
		m_UsePipelineLayout = !desc.VertexAttributes.empty();
		m_VertexStreams.clear();
		BuildPipelineVertexStreams();
	}

	void WebGPUCommandList::BindShaderModule(const RHIShaderModuleRef& module)
	{
		const bool changed = m_Module != module;
		m_Module = module;
		m_TextureCursor = 0;
		if (module != nullptr)
			for (int stage = 0; stage < 2; ++stage)
			{
				if (changed)
				{
					m_Stages[stage].Layout = nullptr;
					m_Stages[stage].LayoutKey.clear();
					m_Stages[stage].Textures.clear();
				}
				ResetStage(stage);
			}
	}

	void WebGPUCommandList::SetRasterState(BlendMode blend, CompareMode depthFunc, bool depthTest, bool depthWrite, CullMode cull)
	{
		m_Blend = blend;
		for (bool& enabled : m_BlendEnabled) enabled = true;
		m_DepthFunc = depthFunc; m_DepthTest = depthTest; m_DepthWrite = depthWrite; m_Cull = cull;
	}

	void WebGPUCommandList::SetBlendMode(BlendMode mode)
	{
		m_Blend = mode;
		for (bool& enabled : m_BlendEnabled) enabled = true;
	}
	void WebGPUCommandList::SetDepthState(CompareMode func, bool test, bool write) { m_DepthFunc = func; m_DepthTest = test; m_DepthWrite = write; }
	void WebGPUCommandList::SetCullMode(CullMode mode) { m_Cull = mode; }
	void WebGPUCommandList::SetColorWriteEnabled(bool enabled) { m_ColorWrite = enabled; }
	void WebGPUCommandList::SetBlendEnabled(unsigned int attachment, bool enabled) { if (attachment < 8) m_BlendEnabled[attachment] = enabled; }

	void WebGPUCommandList::PushRenderTarget()
	{
		m_SavedTargets.push_back({ m_Targets, m_Backbuffer, m_ViewportX, m_ViewportY, m_ViewportWidth, m_ViewportHeight });
	}

	void WebGPUCommandList::PopRenderTarget()
	{
		if (m_SavedTargets.empty()) return;
		const auto saved = m_SavedTargets.back();
		m_SavedTargets.pop_back();
		BeginTarget(saved.Targets, saved.Backbuffer, ClearMode::NONE, Color(0, 0, 0, 1));
		SetViewport(saved.X, saved.Y, saved.Width, saved.Height);
	}

	void WebGPUCommandList::SetPrimitiveMode(RHIPrimitiveMode mode) { m_Primitive = mode; }
	void WebGPUCommandList::SetFillMode(RHIFillMode mode)
	{
		if (mode == RHIFillMode::WIREFRAME) FURYW << "WebGPU wireframe is unsupported; using solid fill";
		m_Fill = RHIFillMode::SOLID;
	}
	void WebGPUCommandList::SetDepthBias(float factor, float units) { m_DepthBiasFactor = factor; m_DepthBiasUnits = units; }
	void WebGPUCommandList::SetVertexBuffer(const RHIBufferRef& buffer, unsigned int stream)
	{
		if (stream < 8)
		{
			m_VertexBufferAliases[stream] = buffer;
			if (m_UsePipelineLayout) BuildPipelineVertexStreams();
		}
	}
	void WebGPUCommandList::SetIndexBuffer(const RHIBufferRef& buffer) { m_IndexBuffer = buffer; }

	void WebGPUCommandList::SetMeshGeometry(const RHIMeshGeometryDesc& desc)
	{
		m_UsePipelineLayout = false;
		m_VertexStreams.clear();
		if (desc.MeshName == nullptr || m_Module == nullptr) return;
		std::unordered_map<const RHIBuffer*, uint64_t> offsets;
		for (int i = 0; i < desc.ChannelCount && i < RHIMeshGeometryDesc::MAX_CHANNELS; ++i)
		{
			const auto& channel = desc.Channels[i];
			if (channel.Attrib < 0) continue;
			VertexStream stream;
			const bool constant = channel.Empty || channel.Buffer == nullptr;
			stream.Buffer = constant ? m_ConstantBuffer : channel.Buffer;
			stream.Stride = constant ? 0 : std::max<uint64_t>(VertexSize(channel), channel.Buffer->GetDesc().Stride);
			WGPUVertexAttribute attribute = {};
			attribute.shaderLocation = static_cast<uint32_t>(channel.Attrib);
			attribute.format = VertexFormat(channel);
			if (!channel.Empty && channel.Buffer != nullptr)
			{
				attribute.offset = offsets[channel.Buffer.get()];
				offsets[channel.Buffer.get()] += VertexSize(channel);
			}
			stream.Attributes.push_back(attribute);
			if (!m_VertexStreams.empty() && m_VertexStreams.back().Buffer == stream.Buffer
				&& m_VertexStreams.back().Stride == stream.Stride && m_VertexStreams.back().StepMode == stream.StepMode)
				m_VertexStreams.back().Attributes.push_back(stream.Attributes.front());
			else
				m_VertexStreams.push_back(std::move(stream));
		}
	}

	void WebGPUCommandList::BuildPipelineVertexStreams()
	{
		std::vector<VertexStream> instances;
		for (const auto& stream : m_VertexStreams)
			if (stream.StepMode == WGPUVertexStepMode_Instance) instances.push_back(stream);
		m_VertexStreams.clear();
		if (m_UsePipelineLayout && m_Pipeline != nullptr && m_Module != nullptr)
		{
			auto* module = static_cast<WebGPUShaderModule*>(m_Module.get());
			const auto& attributes = m_Pipeline->GetDesc().VertexAttributes;
			for (size_t i = 0; i < attributes.size(); ++i)
			{
				const auto& source = attributes[i];
				if (!source.ConstantFill && (source.Stream >= 8 || m_VertexBufferAliases[source.Stream] == nullptr)) continue;
				int location = source.Location;
				if (location < 0 && !source.Name.empty()) location = module->ResolveAttribLocation(source.Name);
				if (location < 0) location = static_cast<int>(i);
				VertexStream stream;
				stream.Buffer = source.ConstantFill ? m_ConstantBuffer : m_VertexBufferAliases[source.Stream];
				stream.Stride = source.ConstantFill ? 0 : (source.Stride > 0 ? source.Stride
					: std::max<uint64_t>(VertexSize(source.Format), stream.Buffer->GetDesc().Stride));
				stream.StepMode = source.Divisor > 0 ? WGPUVertexStepMode_Instance : WGPUVertexStepMode_Vertex;
				WGPUVertexAttribute attribute = {};
				attribute.shaderLocation = static_cast<uint32_t>(location);
				attribute.format = VertexFormat(source.Format);
				attribute.offset = source.Offset;
				stream.Attributes.push_back(attribute);
				if (!m_VertexStreams.empty() && m_VertexStreams.back().Buffer == stream.Buffer
					&& m_VertexStreams.back().Stride == stream.Stride && m_VertexStreams.back().StepMode == stream.StepMode)
					m_VertexStreams.back().Attributes.push_back(stream.Attributes.front());
				else
					m_VertexStreams.push_back(std::move(stream));
			}
		}
		m_VertexStreams.insert(m_VertexStreams.end(), instances.begin(), instances.end());
	}

	void WebGPUCommandList::SetInstanceMatrixStream(const RHIBufferRef& buffer, const char* const attrNames[4])
	{
		m_VertexStreams.erase(std::remove_if(m_VertexStreams.begin(), m_VertexStreams.end(),
			[](const VertexStream& stream) { return stream.StepMode == WGPUVertexStepMode_Instance; }), m_VertexStreams.end());
		if (buffer == nullptr || m_Module == nullptr) return;
		auto* module = static_cast<WebGPUShaderModule*>(m_Module.get());
		VertexStream stream;
		stream.Buffer = buffer;
		stream.Stride = 64;
		stream.StepMode = WGPUVertexStepMode_Instance;
		for (int i = 0; i < 4; ++i)
		{
			const int location = module->ResolveAttribLocation(attrNames[i]);
			if (location < 0) return;
			WGPUVertexAttribute attribute = {};
			attribute.shaderLocation = static_cast<uint32_t>(location);
			attribute.format = WGPUVertexFormat_Float32x4;
			attribute.offset = static_cast<uint64_t>(i * 16);
			stream.Attributes.push_back(attribute);
		}
		m_VertexStreams.push_back(std::move(stream));
	}

	void WebGPUCommandList::SetStorageBuffer(unsigned int binding, const RHIBufferRef& buffer)
	{
		(void)binding; (void)buffer;
		FURYW << "WebGPU renderer storage buffers are unsupported";
	}

	void WebGPUCommandList::ClearStorageBuffer(const RHIBufferRef& buffer, std::uint32_t value)
	{
		(void)buffer; (void)value;
		FURYW << "WebGPU renderer storage buffers are unsupported";
	}

	RHIUniformHandle WebGPUCommandList::ResolveUniform(const std::string& name)
	{
		return m_Module != nullptr ? m_Module->ResolveUniform(name) : -1;
	}

	void WebGPUCommandList::WriteUniform(const std::string& name, const void* data, size_t size)
	{
		if (m_Module == nullptr) return;
		for (int stageIndex = 0; stageIndex < 2; ++stageIndex)
		{
			const auto& stage = static_cast<WebGPUShaderModule*>(m_Module.get())->GetStage(stageIndex == 0 ? 1 : 2);
			for (const auto& member : stage.globals)
				if (member.name == name)
				{
					const size_t bytes = std::min(size, member.size);
					if (member.offset + bytes <= m_Stages[stageIndex].Constants.size())
						std::memcpy(m_Stages[stageIndex].Constants.data() + member.offset, data, bytes);
				}
		}
	}

	void WebGPUCommandList::WriteUniformAt(RHIUniformHandle handle, const void* data, size_t size)
	{
		if (m_Module == nullptr || handle < 0 || handle >= 0x10000) return;
		const auto& entries = static_cast<WebGPUShaderModule*>(m_Module.get())->GetUniforms();
		if (handle >= static_cast<int>(entries.size())) return;
		const auto& entry = entries[handle];
		if (entry.Vertex != nullptr)
		{
			const size_t bytes = std::min(size, entry.Vertex->size);
			if (entry.Vertex->offset + bytes <= m_Stages[0].Constants.size())
				std::memcpy(m_Stages[0].Constants.data() + entry.Vertex->offset, data, bytes);
		}
		if (entry.Fragment != nullptr)
		{
			const size_t bytes = std::min(size, entry.Fragment->size);
			if (entry.Fragment->offset + bytes <= m_Stages[1].Constants.size())
				std::memcpy(m_Stages[1].Constants.data() + entry.Fragment->offset, data, bytes);
		}
	}

	void WebGPUCommandList::SetUniformFloat(const std::string& name, float v0) { WriteUniform(name, &v0, 4); }
	void WebGPUCommandList::SetUniformFloat(const std::string& name, float v0, float v1) { float v[] = { v0, v1 }; WriteUniform(name, v, sizeof(v)); }
	void WebGPUCommandList::SetUniformFloat(const std::string& name, float v0, float v1, float v2) { float v[] = { v0, v1, v2 }; WriteUniform(name, v, sizeof(v)); }
	void WebGPUCommandList::SetUniformFloat(const std::string& name, float v0, float v1, float v2, float v3) { float v[] = { v0, v1, v2, v3 }; WriteUniform(name, v, sizeof(v)); }
	void WebGPUCommandList::SetUniformFloatArray(const std::string& name, int size, int count, const float* value) { WriteUniform(name, value, static_cast<size_t>(size * count * 4)); }
	void WebGPUCommandList::SetUniformInt(const std::string& name, int v0) { WriteUniform(name, &v0, 4); }
	void WebGPUCommandList::SetUniformInt(const std::string& name, int v0, int v1) { int v[] = { v0, v1 }; WriteUniform(name, v, sizeof(v)); }
	void WebGPUCommandList::SetUniformInt(const std::string& name, int v0, int v1, int v2) { int v[] = { v0, v1, v2 }; WriteUniform(name, v, sizeof(v)); }
	void WebGPUCommandList::SetUniformInt(const std::string& name, int v0, int v1, int v2, int v3) { int v[] = { v0, v1, v2, v3 }; WriteUniform(name, v, sizeof(v)); }
	void WebGPUCommandList::SetUniformIntArray(const std::string& name, int size, int count, const int* value) { WriteUniform(name, value, static_cast<size_t>(size * count * 4)); }
	void WebGPUCommandList::SetUniformUInt(const std::string& name, unsigned int v0) { WriteUniform(name, &v0, 4); }
	void WebGPUCommandList::SetUniformMatrix(const std::string& name, const Matrix4& matrix) { WriteUniform(name, matrix.Raw, sizeof(matrix.Raw)); }
	void WebGPUCommandList::SetUniformMatrix(const std::string& name, const float* raw) { WriteUniform(name, raw, 64); }
	void WebGPUCommandList::SetUniformMatrices(const std::string& name, int count, const float* raw) { WriteUniform(name, raw, static_cast<size_t>(count * 64)); }
	void WebGPUCommandList::SetUniformFloatAt(RHIUniformHandle handle, float x) { WriteUniformAt(handle, &x, 4); }
	void WebGPUCommandList::SetUniformFloatAt(RHIUniformHandle handle, float x, float y) { float v[] = { x, y }; WriteUniformAt(handle, v, sizeof(v)); }
	void WebGPUCommandList::SetUniformFloatAt(RHIUniformHandle handle, float x, float y, float z) { float v[] = { x, y, z }; WriteUniformAt(handle, v, sizeof(v)); }
	void WebGPUCommandList::SetUniformFloatAt(RHIUniformHandle handle, float x, float y, float z, float w) { float v[] = { x, y, z, w }; WriteUniformAt(handle, v, sizeof(v)); }
	void WebGPUCommandList::SetUniformIntAt(RHIUniformHandle handle, int x) { WriteUniformAt(handle, &x, 4); }
	void WebGPUCommandList::SetUniformMatrixAt(RHIUniformHandle handle, const float* raw) { WriteUniformAt(handle, raw, 64); }
	void WebGPUCommandList::SetUniformMatricesAt(RHIUniformHandle handle, int count, const float* raw) { WriteUniformAt(handle, raw, static_cast<size_t>(count * 64)); }

	void WebGPUCommandList::SetTexture(const std::string& name, const RHITextureRef& texture)
	{
		if (m_Module == nullptr) return;
		for (int stageIndex = 0; stageIndex < 2; ++stageIndex)
		{
			const auto& stage = static_cast<WebGPUShaderModule*>(m_Module.get())->GetStage(stageIndex == 0 ? 1 : 2);
			for (const auto& binding : stage.wgslBindings)
			{
				if (binding.resourceType.find("texture") == std::string::npos || BaseResourceName(binding.name) != name)
					continue;
				m_Stages[stageIndex].Textures[binding.binding] = texture;
				for (const auto& pair : stage.wgslSamplerPairs)
					if (pair.textureBinding == binding.binding)
						m_Stages[stageIndex].Textures[pair.samplerBinding] = texture;
				for (const auto& sampler : stage.wgslBindings)
					if (sampler.resourceType == "sampler" && sampler.name == name + "_sampler")
						m_Stages[stageIndex].Textures[sampler.binding] = texture;
			}
		}
	}

	int WebGPUCommandList::SetTextureAt(RHIUniformHandle handle, const RHITextureRef& texture)
	{
		if (m_Module == nullptr || texture == nullptr) return m_TextureCursor;
		const std::string name = static_cast<WebGPUShaderModule*>(m_Module.get())->GetTextureName(handle);
		if (name.empty()) return m_TextureCursor;
		SetTexture(name, texture);
		return ++m_TextureCursor;
	}

	void WebGPUCommandList::SetTextureUnitCursor(int unitOffset) { m_TextureCursor = unitOffset; }

	void WebGPUCommandList::BindTextureUnit(const RHITextureRef& texture)
	{
		if (m_Module == nullptr || texture == nullptr) return;
		int index = m_TextureCursor++;
		for (int stageIndex = 0; stageIndex < 2; ++stageIndex)
		{
			const auto& stage = static_cast<WebGPUShaderModule*>(m_Module.get())->GetStage(stageIndex == 0 ? 1 : 2);
			for (const auto& binding : stage.wgslBindings)
			{
				if (binding.resourceType.find("texture") == std::string::npos) continue;
				if (index-- == 0)
				{
					m_Stages[stageIndex].Textures[binding.binding] = texture;
					for (const auto& pair : stage.wgslSamplerPairs)
						if (pair.textureBinding == binding.binding)
							m_Stages[stageIndex].Textures[pair.samplerBinding] = texture;
					return;
				}
			}
		}
	}

	void WebGPUCommandList::ResetStage(unsigned int stageIndex)
	{
		const auto& stage = static_cast<WebGPUShaderModule*>(m_Module.get())->GetStage(stageIndex == 0 ? 1 : 2);
		m_Stages[stageIndex].Constants.assign(stage.globalsBlockSize, 0);
		for (const auto& member : stage.globals)
			if (!member.defaultValue.empty() && member.offset + member.defaultValue.size() <= m_Stages[stageIndex].Constants.size())
				std::memcpy(m_Stages[stageIndex].Constants.data() + member.offset,
					member.defaultValue.data(), member.defaultValue.size());
	}

	WGPUBindGroupLayout WebGPUCommandList::GetLayout(unsigned int stageIndex)
	{
		auto& state = m_Stages[stageIndex];
		const auto& stage = static_cast<WebGPUShaderModule*>(m_Module.get())->GetStage(stageIndex == 0 ? 1 : 2);
		std::ostringstream key;
		for (const auto& binding : stage.wgslBindings)
			key << binding.group << ':' << binding.binding << ':' << binding.stageVisibility << ':'
				<< binding.resourceType << ':' << binding.dimension << ':' << binding.sampledKind << ':'
				<< binding.samplerType << ':' << binding.size << ':' << IsDepthBinding(stageIndex, binding) << ';';
		if (state.Layout != nullptr && state.LayoutKey == key.str())
		{
			++m_LayoutHits;
			return state.Layout;
		}
		auto cached = m_Layouts.find(key.str());
		if (cached != m_Layouts.end())
		{
			++m_LayoutHits;
			state.LayoutKey = key.str();
			return state.Layout = cached->second;
		}
		std::vector<WGPUBindGroupLayoutEntry> entries;
		for (const auto& binding : stage.wgslBindings)
		{
			WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
			entry.binding = static_cast<uint32_t>(binding.binding);
			entry.visibility = binding.stageVisibility == 1 ? WGPUShaderStage_Vertex : WGPUShaderStage_Fragment;
			if (binding.resourceType == "uniform_buffer")
			{
				entry.buffer.type = WGPUBufferBindingType_Uniform;
				entry.buffer.hasDynamicOffset = WGPU_TRUE;
				entry.buffer.minBindingSize = binding.size;
			}
			else if (binding.resourceType == "sampler")
			{
				const WGPUSamplerBindingType type = SamplerType(binding);
				entry.sampler.type = IsDepthBinding(stageIndex, binding) && type != WGPUSamplerBindingType_Comparison
					? WGPUSamplerBindingType_NonFiltering : type;
			}
			else
			{
				const WGPUTextureSampleType type = SampleType(binding);
				entry.texture.sampleType = IsDepthBinding(stageIndex, binding) && type == WGPUTextureSampleType_Float
					? WGPUTextureSampleType_UnfilterableFloat : type;
				entry.texture.viewDimension = ViewDimension(binding.dimension);
				entry.texture.multisampled = binding.resourceType.find("multisampled") != std::string::npos;
			}
			entries.push_back(entry);
		}
		WGPUBindGroupLayoutDescriptor desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
		desc.entryCount = entries.size();
		desc.entries = entries.data();
		WGPUBindGroupLayout layout = wgpuDeviceCreateBindGroupLayout(m_Context.Device, &desc);
		++m_LayoutCreates;
		m_Layouts[key.str()] = layout;
		state.LayoutKey = key.str();
		state.Layout = layout;
		return layout;
	}

	size_t WebGPUCommandList::AllocateUniforms(unsigned int stageIndex)
	{
		++m_UniformWrites;
		auto& state = m_Stages[stageIndex];
		const size_t size = state.Constants.size();
		const size_t alignment = std::max<size_t>(16, m_Context.Limits.minUniformBufferOffsetAlignment);
		state.Offset = (state.Offset + alignment - 1) & ~(alignment - 1);
		if (state.Arena == nullptr || state.Offset + size > state.Capacity)
		{
			if (state.Arena != nullptr)
			{
				WGPUBuffer old = state.Arena;
				webgpu::DeferRetirement(m_Context, m_Context.SubmittedSerial + 1, [old]() {
					wgpuBufferDestroy(old);
					wgpuBufferRelease(old);
				});
			}
			for (auto& [key, group] : state.Groups)
				webgpu::DeferRetirement(m_Context, m_Context.SubmittedSerial + 1, [group = group]() { wgpuBindGroupRelease(group); });
			state.Groups.clear();
			state.Capacity = std::max<size_t>(65536, (state.Offset + size) * 2);
			WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
			desc.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
			desc.size = state.Capacity;
			state.Arena = wgpuDeviceCreateBuffer(m_Context.Device, &desc);
			state.Offset = 0;
		}
		const size_t offset = state.Offset;
		if (size > 0) wgpuQueueWriteBuffer(m_Context.Queue, state.Arena, offset, state.Constants.data(), size);
		state.Offset += std::max<size_t>(alignment, (size + alignment - 1) & ~(alignment - 1));
		return offset;
	}

	RHITextureRef WebGPUCommandList::FallbackTexture(const WgslBinding& binding)
	{
		if (binding.dimension == "2d_array") return m_FallbackArray;
		if (binding.dimension == "cube" || binding.dimension == "cube_array") return m_FallbackCube;
		if (binding.dimension == "3d") return m_Fallback3D;
		return m_Fallback2D;
	}

	bool WebGPUCommandList::IsDepthBinding(unsigned int stageIndex, const WgslBinding& binding)
	{
		const auto& stage = static_cast<WebGPUShaderModule*>(m_Module.get())->GetStage(stageIndex == 0 ? 1 : 2);
		const auto& state = m_Stages[stageIndex];
		const WgslBinding* source = &binding;
		if (binding.resourceType == "sampler")
		{
			source = nullptr;
			for (const auto& pair : stage.wgslSamplerPairs)
				if (pair.samplerBinding == binding.binding)
					for (const auto& candidate : stage.wgslBindings)
						if (candidate.binding == pair.textureBinding) source = &candidate;
		}
		if (source == nullptr || source->resourceType.find("texture") == std::string::npos) return false;
		if (source->resourceType == "depth_texture" || source->resourceType == "depth_multisampled_texture") return true;
		auto found = state.Textures.find(source->binding);
		const RHITextureRef texture = found != state.Textures.end() && found->second != nullptr
			? found->second : FallbackTexture(*source);
		return texture != nullptr && IsDepthFormat(texture->GetDesc().Format);
	}

	WGPUBindGroup WebGPUCommandList::GetBindGroup(unsigned int stageIndex)
	{
		const auto& stage = static_cast<WebGPUShaderModule*>(m_Module.get())->GetStage(stageIndex == 0 ? 1 : 2);
		auto& state = m_Stages[stageIndex];
		auto samplerFor = [&](const WgslBinding& binding, WebGPUTexture* texture) {
			return binding.resourceType == "sampler" && IsDepthBinding(stageIndex, binding)
				&& SamplerType(binding) != WGPUSamplerBindingType_Comparison
				? texture->GetNonFilteringSampler() : texture->GetSampler();
		};
		std::ostringstream key;
		key << GetLayout(stageIndex) << ':' << state.Arena << ':';
		for (const auto& binding : stage.wgslBindings)
		{
			auto found = state.Textures.find(binding.binding);
			const RHITextureRef texture = found != state.Textures.end() && found->second != nullptr
				? found->second : FallbackTexture(binding);
			auto* native = static_cast<WebGPUTexture*>(texture.get());
			key << binding.binding << ':' << (texture != nullptr ? texture->GetNativeHandle() : 0)
				<< ':' << native->GetView() << ':' << samplerFor(binding, native) << ';';
		}
		auto cached = state.Groups.find(key.str());
		if (cached != state.Groups.end())
		{
			++m_GroupHits;
			return cached->second;
		}
		std::vector<WGPUBindGroupEntry> entries;
		for (const auto& binding : stage.wgslBindings)
		{
			auto found = state.Textures.find(binding.binding);
			const RHITextureRef texture = found != state.Textures.end() && found->second != nullptr
				? found->second : FallbackTexture(binding);
			WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
			entry.binding = static_cast<uint32_t>(binding.binding);
			if (binding.resourceType == "uniform_buffer")
			{
				entry.buffer = state.Arena;
				entry.size = binding.size;
			}
			else if (binding.resourceType == "sampler")
				entry.sampler = samplerFor(binding, static_cast<WebGPUTexture*>(texture.get()));
			else
				entry.textureView = static_cast<WebGPUTexture*>(texture.get())->GetView();
			entries.push_back(entry);
		}
		WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
		desc.layout = GetLayout(stageIndex);
		desc.entryCount = entries.size();
		desc.entries = entries.data();
		WGPUBindGroup group = wgpuDeviceCreateBindGroup(m_Context.Device, &desc);
		++m_GroupCreates;
		state.Groups[key.str()] = group;
		return group;
	}

	WGPURenderPipeline WebGPUCommandList::GetPipeline()
	{
		if (m_Module == nullptr || m_Pass == nullptr) return nullptr;
		auto* module = static_cast<WebGPUShaderModule*>(m_Module.get());
		std::vector<WGPUVertexBufferLayout> buffers;
		std::vector<std::vector<WGPUVertexAttribute>> attributes;
		for (const auto& stream : m_VertexStreams)
		{
			attributes.push_back(stream.Attributes);
			WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
			buffer.arrayStride = stream.Stride;
			buffer.stepMode = stream.StepMode;
			buffer.attributeCount = stream.Attributes.size();
			buffer.attributes = attributes.back().data();
			buffers.push_back(buffer);
		}
		std::vector<WGPUColorTargetState> targets;
		std::vector<WGPUBlendState> blends;
		blends.reserve(m_ColorFormats.size());
		for (size_t i = 0; i < m_ColorFormats.size(); ++i)
		{
			WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
			target.format = m_ColorFormats[i];
			target.writeMask = m_ColorWrite ? WGPUColorWriteMask_All : WGPUColorWriteMask_None;
			if (m_Blend != BlendMode::REPLACE && (i >= 8 || m_BlendEnabled[i]))
			{
				blends.push_back(BlendState(m_Blend));
				target.blend = &blends.back();
			}
			targets.push_back(target);
		}
		WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
		fragment.module = module->GetFragmentModule();
		const char* fragmentEntry = module->GetFragmentEntry();
		fragment.entryPoint = { fragmentEntry, std::strlen(fragmentEntry) };
		fragment.targetCount = targets.size();
		fragment.targets = targets.data();
		WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
		depth.format = m_DepthFormat;
		depth.depthWriteEnabled = m_DepthTest && m_DepthWrite ? WGPUOptionalBool_True : WGPUOptionalBool_False;
		depth.depthCompare = m_DepthTest ? Compare(m_DepthFunc) : WGPUCompareFunction_Always;
		depth.depthBias = static_cast<int32_t>(m_DepthBiasUnits);
		depth.depthBiasSlopeScale = m_DepthBiasFactor;
		WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
		desc.vertex.module = module->GetVertexModule();
		const char* entry = module->GetVertexEntry(m_Offscreen);
		desc.vertex.entryPoint = { entry, std::strlen(entry) };
		desc.vertex.bufferCount = buffers.size();
		desc.vertex.buffers = buffers.data();
		desc.primitive.topology = Primitive(m_Primitive);
		desc.primitive.frontFace = m_Offscreen ? WGPUFrontFace_CW : WGPUFrontFace_CCW;
		desc.primitive.cullMode = Cull(m_Cull);
		if (m_HasDepth) desc.depthStencil = &depth;
		desc.fragment = &fragment;

		WGPUBindGroupLayout stageLayouts[] = { GetLayout(0), GetLayout(1) };
		std::ostringstream key;
		key << module->GetVertexModule() << ':' << module->GetFragmentModule() << ':' << entry << ':' << fragmentEntry << ':'
			<< stageLayouts[0] << ':' << stageLayouts[1] << ':'
			<< static_cast<unsigned int>(m_Primitive) << ':' << static_cast<unsigned int>(m_Blend) << ':' << static_cast<unsigned int>(m_DepthFunc) << ':' << m_DepthTest << ':' << m_DepthWrite
			<< ':' << m_ColorWrite << ':' << static_cast<unsigned int>(m_Cull) << ':' << m_DepthBiasFactor << ':' << m_DepthBiasUnits << ':';
		for (const auto& buffer : buffers)
		{
			key << buffer.arrayStride << ':' << buffer.stepMode << ':';
			for (size_t i = 0; i < buffer.attributeCount; ++i)
				key << buffer.attributes[i].shaderLocation << ':' << buffer.attributes[i].format << ':' << buffer.attributes[i].offset << ';';
		}
		for (const auto& target : targets) key << target.format << ':' << target.writeMask << ':' << (target.blend != nullptr) << ';';
		if (m_HasDepth) key << depth.format << ':' << depth.depthWriteEnabled << ':' << depth.depthCompare;
		auto cached = m_Pipelines.find(key.str());
		if (cached != m_Pipelines.end())
		{
			++m_PipelineHits;
			return cached->second;
		}
		WGPUPipelineLayoutDescriptor layoutDesc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
		layoutDesc.bindGroupLayoutCount = 2;
		layoutDesc.bindGroupLayouts = stageLayouts;
		WGPUPipelineLayout layout = wgpuDeviceCreatePipelineLayout(m_Context.Device, &layoutDesc);
		desc.layout = layout;
		WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(m_Context.Device, &desc);
		++m_PipelineCreates;
		wgpuPipelineLayoutRelease(layout);
		m_Pipelines[key.str()] = pipeline;
		return pipeline;
	}

	void WebGPUCommandList::BindVertexStreams()
	{
		uint32_t slot = 0;
		for (const auto& stream : m_VertexStreams)
		{
			if (stream.Buffer != nullptr)
				wgpuRenderPassEncoderSetVertexBuffer(m_Pass, slot, static_cast<WebGPUBuffer*>(stream.Buffer.get())->Get(), 0,
					stream.Buffer->GetDesc().Size);
			++slot;
		}
	}

	void WebGPUCommandList::BindStage(unsigned int stageIndex)
	{
		const auto& stage = static_cast<WebGPUShaderModule*>(m_Module.get())->GetStage(stageIndex == 0 ? 1 : 2);
		uint32_t offset = 0;
		uint32_t dynamicCount = 0;
		for (const auto& binding : stage.wgslBindings)
			if (binding.resourceType == "uniform_buffer")
			{
				offset = static_cast<uint32_t>(AllocateUniforms(stageIndex));
				dynamicCount = 1;
				break;
			}
		wgpuRenderPassEncoderSetBindGroup(m_Pass, stageIndex, GetBindGroup(stageIndex), dynamicCount,
			dynamicCount != 0 ? &offset : nullptr);
	}

	void WebGPUCommandList::Draw(unsigned int vertexCount, unsigned int firstVertex)
	{
		DrawInstanced(vertexCount, 1, firstVertex);
	}

	void WebGPUCommandList::DrawInstanced(unsigned int vertexCount, unsigned int instanceCount, unsigned int firstVertex)
	{
		EnsureTargetLayersCurrent();
		WGPURenderPipeline pipeline = GetPipeline();
		if (pipeline == nullptr) return;
		wgpuRenderPassEncoderSetPipeline(m_Pass, pipeline);
		BindVertexStreams();
		BindStage(0);
		BindStage(1);
		wgpuRenderPassEncoderDraw(m_Pass, vertexCount, instanceCount, firstVertex, 0);
	}

	void WebGPUCommandList::DrawIndexed(unsigned int indexCount, unsigned int firstIndex, int vertexUniformOffset)
	{
		DrawIndexedInstanced(indexCount, 1, firstIndex, vertexUniformOffset);
	}

	void WebGPUCommandList::DrawIndexedInstanced(unsigned int indexCount, unsigned int instanceCount,
		unsigned int firstIndex, int vertexUniformOffset)
	{
		EnsureTargetLayersCurrent();
		WGPURenderPipeline pipeline = GetPipeline();
		if (pipeline == nullptr || m_IndexBuffer == nullptr) return;
		wgpuRenderPassEncoderSetPipeline(m_Pass, pipeline);
		BindVertexStreams();
		const auto& desc = m_IndexBuffer->GetDesc();
		wgpuRenderPassEncoderSetIndexBuffer(m_Pass, static_cast<WebGPUBuffer*>(m_IndexBuffer.get())->Get(),
			desc.Index32 ? WGPUIndexFormat_Uint32 : WGPUIndexFormat_Uint16, 0, desc.Size);
		BindStage(0);
		BindStage(1);
		wgpuRenderPassEncoderDrawIndexed(m_Pass, indexCount, instanceCount, firstIndex, vertexUniformOffset, 0);
	}

	bool WebGPUCommandList::CopyBuffer(const RHIBufferRef& source, const RHIBufferRef& destination,
		size_t size, size_t sourceOffset, size_t destinationOffset)
	{
		if (source == nullptr || destination == nullptr || size == 0) return false;
		EndRenderTargets();
		WGPUCommandEncoder encoder = m_Context.FrameEncoder;
		WGPUCommandEncoderDescriptor desc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
		if (encoder == nullptr) encoder = wgpuDeviceCreateCommandEncoder(m_Context.Device, &desc);
		wgpuCommandEncoderCopyBufferToBuffer(encoder, static_cast<WebGPUBuffer*>(source.get())->Get(), sourceOffset,
			static_cast<WebGPUBuffer*>(destination.get())->Get(), destinationOffset, size);
		if (m_Context.FrameEncoder != nullptr) return true;
		const bool result = webgpu::SubmitCommands(m_Context, encoder);
		wgpuCommandEncoderRelease(encoder);
		return result;
	}

	void WebGPUCommandList::Dispatch(unsigned int groupsX, unsigned int groupsY, unsigned int groupsZ)
	{
		(void)groupsX; (void)groupsY; (void)groupsZ;
		FURYW << "WebGPU compute dispatch is unsupported";
	}

	void WebGPUCommandList::Blit(const RHITextureRef& src, const RHITextureRef& dst, int srcWidth, int srcHeight,
		int dstWidth, int dstHeight, bool linearFilter)
	{
		(void)linearFilter;
		if (src == nullptr || dst == nullptr || srcWidth != dstWidth || srcHeight != dstHeight)
		{
			FURYW << "WebGPU Blit requires identical unscaled extents";
			return;
		}
		EndRenderTargets();
		CopyTexture(m_Context, *static_cast<WebGPUTexture*>(src.get()), *static_cast<WebGPUTexture*>(dst.get()));
	}
}
