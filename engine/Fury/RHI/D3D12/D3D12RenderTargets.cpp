#include "Fury/RHI/D3D12/D3D12RenderTargets.h"

#if FURY_RHI_D3D12

#include "Fury/Log.h"
#include "Fury/RHI/D3D12/D3D12EnumMap.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"

namespace fury
{
	namespace
	{
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> CreateViewHeap(ID3D12Device *device,
			D3D12_DESCRIPTOR_HEAP_TYPE type)
		{
			D3D12_DESCRIPTOR_HEAP_DESC desc = {};
			desc.Type = type;
			desc.NumDescriptors = 1;
			desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
			Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
			return SUCCEEDED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap))) ? heap : nullptr;
		}
	}

	std::shared_ptr<D3D12RenderTargetSet> D3D12RenderTargetSet::Create(RHID3D12Device *device,
		const RHIRenderTargetSetDesc &desc)
	{
		if (device == nullptr || (desc.Colors.empty() && !desc.HasDepth)
			|| desc.Colors.size() > D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT)
			return nullptr;
		auto out = std::shared_ptr<D3D12RenderTargetSet>(new D3D12RenderTargetSet());
		out->m_Device = device;
		out->m_HasDepth = desc.HasDepth;
		const auto adopt = [](const RHIRenderTargetAttachment &source, AttachmentState &dest, bool depth) {
			dest.Texture = std::static_pointer_cast<D3D12Texture>(source.Texture);
			dest.MipLevel = source.MipLevel;
			dest.Layer = source.Layer;
			dest.CubeFace = source.CubeFace;
			if (!dest.Texture || D3D12EnumMap::IsDepthFormat(dest.Texture->GetDesc().Format) != depth)
				return false;
			const D3D12_RESOURCE_FLAGS flags = dest.Texture->Get()->GetDesc().Flags;
			return depth ? (flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) != 0
				: (flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0;
		};
		for (const auto &color : desc.Colors)
		{
			AttachmentState state;
			if (!adopt(color, state, false)) return nullptr;
			out->m_Colors.push_back(std::move(state));
		}
		if (desc.HasDepth && !adopt(desc.Depth, out->m_Depth, true)) return nullptr;
		const auto &extentState = out->m_Colors.empty() ? out->m_Depth : out->m_Colors[0];
		const auto &extent = extentState.Texture;
		const int extentMip = std::max(extentState.MipLevel, 0);
		out->m_Width = std::max(1, extent->GetDesc().Width >> extentMip);
		out->m_Height = std::max(1, extent->GetDesc().Height >> extentMip);
		for (const auto &color : out->m_Colors)
		{
			const int mip = std::max(color.MipLevel, 0);
			if (std::max(1, color.Texture->GetDesc().Width >> mip) != out->m_Width
				|| std::max(1, color.Texture->GetDesc().Height >> mip) != out->m_Height)
				return nullptr;
		}
		if (out->m_HasDepth)
		{
			const int mip = std::max(out->m_Depth.MipLevel, 0);
			if (std::max(1, out->m_Depth.Texture->GetDesc().Width >> mip) != out->m_Width
				|| std::max(1, out->m_Depth.Texture->GetDesc().Height >> mip) != out->m_Height)
				return nullptr;
		}
		return out;
	}

	D3D12RenderTargetSet::~D3D12RenderTargetSet()
	{
		if (m_Device == nullptr) return;
		for (const auto &view : m_Views)
			if (view.Heap) m_Device->RetireNativeResourceForFrame(view.Heap.Get());
	}

	RHITextureRef D3D12RenderTargetSet::GetColorTexture(unsigned int index) const
	{
		return index < m_Colors.size() ? m_Colors[index].Texture : nullptr;
	}

	RHITextureRef D3D12RenderTargetSet::GetDepthTexture() const
	{
		return m_HasDepth ? m_Depth.Texture : nullptr;
	}

	bool D3D12RenderTargetSet::IsAttachmentLayered(unsigned int index) const
	{
		const AttachmentState &state = index >= m_Colors.size() ? m_Depth : m_Colors[index];
		return state.Layer < 0 && state.CubeFace < 0;
	}

	unsigned int D3D12RenderTargetSet::GetAttachmentLayerCount(unsigned int index) const
	{
		const AttachmentState &state = index >= m_Colors.size() ? m_Depth : m_Colors[index];
		if (state.Texture == nullptr) return 0;
		return state.Texture->GetDesc().Type == TextureType::TEXTURE_3D
			? static_cast<unsigned int>(std::max(1, state.Texture->GetDesc().Depth >> std::max(state.MipLevel, 0)))
			: state.Texture->GetLayerCount();
	}

	void D3D12RenderTargetSet::SetAttachmentLayer(unsigned int index, int layer)
	{
		if (index >= m_Colors.size()) m_Depth.Layer = layer;
		else m_Colors[index].Layer = layer;
	}

	void D3D12RenderTargetSet::SetAttachmentCubeFace(unsigned int index, int face)
	{
		if (index >= m_Colors.size()) m_Depth.CubeFace = face;
		else m_Colors[index].CubeFace = face;
	}

	void D3D12RenderTargetSet::ResolveSlice(const AttachmentState &state, TextureType type,
		unsigned int &mipLevel, unsigned int &slice)
	{
		mipLevel = static_cast<unsigned int>(std::max(state.MipLevel, 0));
		if (type == TextureType::TEXTURE_CUBE_MAP)
			slice = state.CubeFace >= 0 ? static_cast<unsigned int>(state.CubeFace) : 0;
		else if (state.Layer >= 0)
			slice = static_cast<unsigned int>(state.Layer);
		else
			slice = 0;
	}

	uint32_t D3D12RenderTargetSet::GetAttachmentSubresource(unsigned int index) const
	{
		const AttachmentState &state = index >= m_Colors.size() ? m_Depth : m_Colors[index];
		unsigned int mip = 0, slice = 0;
		ResolveSlice(state, state.Texture->GetDesc().Type, mip, slice);
		return state.Texture->GetSubresourceIndex(static_cast<int>(mip), static_cast<int>(slice));
	}

	D3D12_CPU_DESCRIPTOR_HANDLE D3D12RenderTargetSet::GetAttachmentView(unsigned int index)
	{
		if (index > m_Colors.size() || (index == m_Colors.size() && !m_HasDepth)) return {};
		const bool isDepth = index >= m_Colors.size();
		const AttachmentState &state = isDepth ? m_Depth : m_Colors[index];
		const auto &texture = state.Texture;
		for (const auto &entry : m_Views)
			if (entry.Texture == texture.get() && entry.MipLevel == state.MipLevel
				&& entry.Layer == state.Layer && entry.CubeFace == state.CubeFace)
				return entry.Handle;

		unsigned int mip = 0, slice = 0;
		const TextureType type = texture->GetDesc().Type;
		ResolveSlice(state, type, mip, slice);
		if (mip >= texture->GetMipCount()) return {};
		const bool layered = state.Layer < 0 && state.CubeFace < 0;
		const unsigned int depthSlices = static_cast<unsigned int>(std::max(1, texture->GetDesc().Depth >> mip));
		if ((type == TextureType::TEXTURE_3D && !layered && slice >= depthSlices)
			|| (type != TextureType::TEXTURE_3D && !layered && slice >= texture->GetLayerCount())
			|| (isDepth && type == TextureType::TEXTURE_3D))
		{
			FURYE << "D3D12 attachment view rejected: type=" << static_cast<int>(type)
				<< " mip=" << mip << " slice=" << slice << " layered=" << layered
				<< " layers=" << texture->GetLayerCount() << " depthSlices=" << depthSlices;
			return {};
		}

		auto heap = CreateViewHeap(m_Device->GetNativeDevice(),
			isDepth ? D3D12_DESCRIPTOR_HEAP_TYPE_DSV : D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
		if (!heap) return {};
		ViewEntry entry;
		entry.Texture = texture.get();
		entry.MipLevel = state.MipLevel;
		entry.Layer = state.Layer;
		entry.CubeFace = state.CubeFace;
		entry.Heap = heap;
		entry.Handle = heap->GetCPUDescriptorHandleForHeapStart();
		if (isDepth)
		{
			D3D12_DEPTH_STENCIL_VIEW_DESC view = {};
			view.Format = D3D12EnumMap::PixelFormat(texture->GetDesc().Format);
			switch (type)
			{
			case TextureType::TEXTURE_1D:
				view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE1D;
				view.Texture1D.MipSlice = mip;
				break;
			case TextureType::TEXTURE_2D_ARRAY:
			case TextureType::TEXTURE_CUBE_MAP:
				view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
				view.Texture2DArray.MipSlice = mip;
				view.Texture2DArray.FirstArraySlice = layered ? 0 : slice;
				view.Texture2DArray.ArraySize = layered ? texture->GetLayerCount() : 1;
				break;
			default:
				view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
				view.Texture2D.MipSlice = mip;
				break;
			}
			m_Device->GetNativeDevice()->CreateDepthStencilView(texture->Get(), &view, entry.Handle);
		}
		else
		{
			D3D12_RENDER_TARGET_VIEW_DESC view = {};
			view.Format = D3D12EnumMap::PixelFormat(texture->GetDesc().Format);
			switch (type)
			{
			case TextureType::TEXTURE_1D:
				view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE1D;
				view.Texture1D.MipSlice = mip;
				break;
			case TextureType::TEXTURE_2D_ARRAY:
			case TextureType::TEXTURE_CUBE_MAP:
				view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
				view.Texture2DArray.MipSlice = mip;
				view.Texture2DArray.FirstArraySlice = layered ? 0 : slice;
				view.Texture2DArray.ArraySize = layered ? texture->GetLayerCount() : 1;
				break;
			case TextureType::TEXTURE_3D:
				view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D;
				view.Texture3D.MipSlice = mip;
				view.Texture3D.FirstWSlice = layered ? 0 : slice;
				view.Texture3D.WSize = layered ? depthSlices : 1;
				break;
			default:
				view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
				view.Texture2D.MipSlice = mip;
				break;
			}
			m_Device->GetNativeDevice()->CreateRenderTargetView(texture->Get(), &view, entry.Handle);
		}
		m_Views.push_back(std::move(entry));
		return m_Views.back().Handle;
	}
}

#endif // FURY_RHI_D3D12
