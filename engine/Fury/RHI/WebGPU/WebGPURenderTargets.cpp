#include "Fury/RHI/WebGPU/WebGPURenderTargets.h"

#include "Fury/Log.h"
#include "Fury/RHI/WebGPU/WebGPUEnumMap.h"

namespace fury
{
	WebGPURenderTargetSet::WebGPURenderTargetSet(webgpu::WgpuContext& context, const RHIRenderTargetSetDesc& desc)
		: m_Context(&context), m_HasDepth(desc.HasDepth)
	{
		auto adopt = [](const RHIRenderTargetAttachment& source, Attachment& destination) {
			destination.Texture = source.Texture;
			destination.MipLevel = source.MipLevel;
			destination.Layer = source.Layer;
			destination.CubeFace = source.CubeFace;
		};
		for (const auto& color : desc.Colors)
		{
			Attachment attachment;
			adopt(color, attachment);
			m_Colors.push_back(std::move(attachment));
		}
		adopt(desc.Depth, m_Depth);
		const auto& extent = m_Colors.empty() ? m_Depth.Texture : m_Colors[0].Texture;
		if (extent == nullptr) return;
		m_Width = extent->GetDesc().Width;
		m_Height = extent->GetDesc().Height;
		for (const auto& color : m_Colors)
			if (color.Texture == nullptr || color.Texture->GetDesc().Width != m_Width
				|| color.Texture->GetDesc().Height != m_Height)
			{
				m_Width = m_Height = 0;
				return;
			}
		if (m_HasDepth && (m_Depth.Texture == nullptr || m_Depth.Texture->GetDesc().Width != m_Width
			|| m_Depth.Texture->GetDesc().Height != m_Height))
		{
			m_Width = m_Height = 0;
			return;
		}
		for (auto& color : m_Colors) Refresh(color);
		if (m_HasDepth) Refresh(m_Depth);
	}

	WebGPURenderTargetSet::~WebGPURenderTargetSet()
	{
		for (auto& color : m_Colors)
			if (color.View != nullptr)
				webgpu::DeferRetirement(*m_Context, m_Context->SubmittedSerial,
					[view = color.View]() { wgpuTextureViewRelease(view); });
		if (m_Depth.View != nullptr)
			webgpu::DeferRetirement(*m_Context, m_Context->SubmittedSerial,
				[view = m_Depth.View]() { wgpuTextureViewRelease(view); });
	}

	void WebGPURenderTargetSet::Refresh(Attachment& attachment)
	{
		if (attachment.View != nullptr)
			webgpu::DeferRetirement(*m_Context, m_Context->SubmittedSerial,
				[view = attachment.View]() { wgpuTextureViewRelease(view); });
		attachment.View = nullptr;
		if (attachment.Texture == nullptr) return;
		auto* texture = static_cast<WebGPUTexture*>(attachment.Texture.get());
		const int slice = attachment.CubeFace >= 0 ? attachment.CubeFace : (attachment.Layer >= 0 ? attachment.Layer : 0);
		attachment.View = texture->CreateView(attachment.MipLevel,
			attachment.Texture->GetDesc().Type == TextureType::TEXTURE_3D ? -1 : slice);
	}

	RHITextureRef WebGPURenderTargetSet::GetColorTexture(unsigned int index) const
	{
		return index < m_Colors.size() ? m_Colors[index].Texture : nullptr;
	}

	RHITextureRef WebGPURenderTargetSet::GetDepthTexture() const
	{
		return m_HasDepth ? m_Depth.Texture : nullptr;
	}

	void WebGPURenderTargetSet::SetAttachmentLayer(unsigned int index, int layer)
	{
		if (index < m_Colors.size()) m_Colors[index].Layer = layer;
		else m_Depth.Layer = layer;
		Refresh(index < m_Colors.size() ? m_Colors[index] : m_Depth);
	}

	void WebGPURenderTargetSet::SetAttachmentCubeFace(unsigned int index, int face)
	{
		if (index < m_Colors.size()) m_Colors[index].CubeFace = face;
		else m_Depth.CubeFace = face;
		Refresh(index < m_Colors.size() ? m_Colors[index] : m_Depth);
	}

	uintptr_t WebGPURenderTargetSet::GetNativeHandle() const
	{
		return reinterpret_cast<uintptr_t>(m_Colors.empty() ? m_Depth.View : m_Colors[0].View);
	}

	std::shared_ptr<WebGPURenderTargetSet> CreateRenderTargetSet(webgpu::WgpuContext& context,
		const RHIRenderTargetSetDesc& desc)
	{
		if (desc.Colors.empty() && !desc.HasDepth) return nullptr;
		auto result = std::make_shared<WebGPURenderTargetSet>(context, desc);
		if (result->GetWidth() <= 0 || result->GetHeight() <= 0) return nullptr;
		for (const auto& color : result->GetColors())
			if (color.View == nullptr) return nullptr;
		if (result->HasDepth() && result->GetDepth().View == nullptr) return nullptr;
		return result;
	}

	bool CopyTexture(webgpu::WgpuContext& context, WebGPUTexture& source, WebGPUTexture& destination)
	{
		const auto& src = source.GetDesc();
		const auto& dst = destination.GetDesc();
		if (src.Width != dst.Width || src.Height != dst.Height || src.Format != dst.Format
			|| src.Type != dst.Type || (src.Type != TextureType::TEXTURE_2D && src.Depth != dst.Depth))
		{
			FURYW << "WebGPU texture copy requires identical unscaled textures";
			return false;
		}
		WGPUCommandEncoder encoder = context.FrameEncoder;
		WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
		if (encoder == nullptr) encoder = wgpuDeviceCreateCommandEncoder(context.Device, &encoderDesc);
		const unsigned int slices = src.Type == TextureType::TEXTURE_2D ? 1 : static_cast<unsigned int>(src.Depth);
		for (unsigned int slice = 0; slice < slices; ++slice)
		{
			WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
			from.texture = source.Get();
			from.origin.z = slice;
			WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
			to.texture = destination.Get();
			to.origin.z = slice;
			const unsigned int edge = WebGPUEnumMap::BlockEdge(src.Format);
			const WGPUExtent3D extent = { ((static_cast<uint32_t>(src.Width) + edge - 1) / edge) * edge,
				((static_cast<uint32_t>(src.Height) + edge - 1) / edge) * edge, 1 };
			wgpuCommandEncoderCopyTextureToTexture(encoder, &from, &to, &extent);
		}
		if (context.FrameEncoder != nullptr) return true;
		const bool result = webgpu::SubmitCommands(context, encoder);
		wgpuCommandEncoderRelease(encoder);
		return result;
	}
}
