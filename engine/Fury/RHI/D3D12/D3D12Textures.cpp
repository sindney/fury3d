#include "Fury/RHI/D3D12/D3D12Textures.h"

#if FURY_RHI_D3D12

#include "Fury/Log.h"
#include "Fury/RHI/D3D12/D3D12EnumMap.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <set>

namespace fury
{
	namespace
	{
		unsigned int ClampMipCount(int requested, int width, int height, int depth)
		{
			unsigned int dim = static_cast<unsigned int>(std::max(std::max(width, height), depth));
			unsigned int maxMips = 1;
			while (dim > 1)
			{
				dim >>= 1;
				++maxMips;
			}
			requested = std::max(requested, 1);
			return std::min(static_cast<unsigned int>(requested), maxMips);
		}

		std::wstring Widen(const std::string &text)
		{
			if (text.empty()) return L"Fury.D3D12.Texture";
			const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			if (length <= 0) return L"Fury.D3D12.Texture";
			std::wstring out(static_cast<size_t>(length), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
			return out;
		}

		void RecordTransition(ID3D12GraphicsCommandList *commands, ID3D12Resource *resource,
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

		bool IsFloatFormat(TextureFormat format)
		{
			switch (format)
			{
			case TextureFormat::R16F: case TextureFormat::R32F:
			case TextureFormat::RG16F: case TextureFormat::RG32F:
			case TextureFormat::RGB16F: case TextureFormat::RGB32F:
			case TextureFormat::RGBA16F: case TextureFormat::RGBA32F:
				return true;
			default:
				return false;
			}
		}

		bool IsHalfFormat(TextureFormat format)
		{
			return format == TextureFormat::R16F || format == TextureFormat::RG16F
				|| format == TextureFormat::RGB16F || format == TextureFormat::RGBA16F;
		}

		unsigned short FloatToHalf(float value)
		{
			unsigned int bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			const unsigned int sign = (bits >> 16) & 0x8000u;
			const unsigned int rawExponent = (bits >> 23) & 0xFFu;
			const int exponent = static_cast<int>(rawExponent) - 127 + 15;
			unsigned int mantissa = bits & 0x007FFFFFu;
			if (rawExponent == 0xFFu)
				return static_cast<unsigned short>(sign | 0x7C00u | (mantissa != 0 ? 0x0200u : 0u));
			if (exponent >= 31) return static_cast<unsigned short>(sign | 0x7C00u);
			if (exponent <= 0)
			{
				if (exponent < -10) return static_cast<unsigned short>(sign);
				mantissa |= 0x00800000u;
				const unsigned int shift = static_cast<unsigned int>(14 - exponent);
				unsigned int result = mantissa >> shift;
				const unsigned int rest = mantissa & ((1u << shift) - 1u);
				const unsigned int halfway = 1u << (shift - 1);
				if (rest > halfway || (rest == halfway && (result & 1u))) ++result;
				return static_cast<unsigned short>(sign | result);
			}
			unsigned int result = sign | (static_cast<unsigned int>(exponent) << 10) | (mantissa >> 13);
			const unsigned int rest = mantissa & 0x1FFFu;
			if (rest > 0x1000u || (rest == 0x1000u && (result & 1u))) ++result;
			return static_cast<unsigned short>(result);
		}

		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> CreateCpuHeap(ID3D12Device *device,
			D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t count)
		{
			D3D12_DESCRIPTOR_HEAP_DESC desc = {};
			desc.Type = type;
			desc.NumDescriptors = count;
			desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
			Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
			return SUCCEEDED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap))) ? heap : nullptr;
		}
	}

	std::shared_ptr<D3D12Texture> D3D12Texture::Create(RHID3D12Device *device, const RHITextureDesc &desc)
	{
		if (device == nullptr || device->GetNativeDevice() == nullptr || desc.Width <= 0 || desc.Height <= 0
			|| D3D12EnumMap::PixelFormat(desc.Format) == DXGI_FORMAT_UNKNOWN
			|| (desc.Type == TextureType::TEXTURE_3D && desc.Depth <= 0))
			return nullptr;
		if (desc.Type == TextureType::TEXTURE_1D && desc.Height != 1) return nullptr;
		if (desc.Type == TextureType::TEXTURE_3D && D3D12EnumMap::BlockEdge(desc.Format) > 1) return nullptr;
		if (desc.RenderTarget && D3D12EnumMap::BlockEdge(desc.Format) > 1) return nullptr;

		auto out = std::shared_ptr<D3D12Texture>(new D3D12Texture());
		out->m_Device = device;
		out->m_Desc = desc;
		out->m_Desc.Depth = std::max(desc.Depth, 1);
		out->m_MipCount = ClampMipCount(desc.MipLevels, desc.Width, desc.Height,
			desc.Type == TextureType::TEXTURE_3D ? desc.Depth : 1);
		out->m_LayerCount = desc.Type == TextureType::TEXTURE_CUBE_MAP ? 6
			: (desc.Type == TextureType::TEXTURE_2D_ARRAY ? static_cast<unsigned int>(out->m_Desc.Depth) : 1);
		out->m_Desc.MipLevels = static_cast<int>(out->m_MipCount);

		D3D12_RESOURCE_DESC native = {};
		native.Dimension = D3D12EnumMap::TextureDimension(desc.Type);
		native.Width = static_cast<UINT64>(desc.Width);
		native.Height = static_cast<UINT32>(desc.Height);
		native.DepthOrArraySize = static_cast<UINT16>(desc.Type == TextureType::TEXTURE_3D
			? out->m_Desc.Depth : out->m_LayerCount);
		native.MipLevels = static_cast<UINT16>(out->m_MipCount);
		native.Format = D3D12EnumMap::ResourceFormat(desc.Format);
		native.SampleDesc.Count = 1;
		native.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		const bool depth = D3D12EnumMap::IsDepthFormat(desc.Format);
		const bool mipRenderable = out->m_MipCount > 1 && !depth && D3D12EnumMap::BlockEdge(desc.Format) == 1;
		if (desc.RenderTarget || mipRenderable)
			native.Flags = depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
		const D3D12_RESOURCE_STATES initialState = desc.RenderTarget && !depth
			? D3D12_RESOURCE_STATE_RENDER_TARGET
			: (D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		D3D12_CLEAR_VALUE clear = {};
		clear.Format = D3D12EnumMap::PixelFormat(desc.Format);
		if (depth) clear.DepthStencil.Depth = 1.0f;
		const D3D12_CLEAR_VALUE *clearPtr = desc.RenderTarget ? &clear : nullptr;
		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = D3D12_HEAP_TYPE_DEFAULT;
		const HRESULT hr = device->GetNativeDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
			&native, initialState, clearPtr, IID_PPV_ARGS(&out->m_Resource));
		if (FAILED(hr))
		{
			FURYE << "D3D12Texture: allocation failed for '" << desc.Name << "' with 0x" << std::hex
				<< static_cast<unsigned int>(hr) << std::dec;
			return nullptr;
		}
		const std::wstring name = Widen(desc.Name);
		out->m_Resource->SetName(name.c_str());
		const uint32_t subresources = out->m_MipCount * (desc.Type == TextureType::TEXTURE_3D ? 1 : out->m_LayerCount)
			* (D3D12EnumMap::IsStencilFormat(desc.Format) ? 2 : 1);
		out->m_States.assign(subresources, initialState);
		out->m_SrvHeap = CreateCpuHeap(device->GetNativeDevice(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1);
		out->m_SamplerHeap = CreateCpuHeap(device->GetNativeDevice(), D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1);
		if (!out->m_SrvHeap || !out->m_SamplerHeap || !out->CreateWholeView()) return nullptr;
		out->ApplySampler(desc.Sampler);
		return out;
	}

	D3D12Texture::~D3D12Texture()
	{
		if (m_Device == nullptr) return;
		if (m_Resource) m_Device->RetireNativeResourceForFrame(m_Resource.Get());
		if (m_SrvHeap) m_Device->RetireNativeResourceForFrame(m_SrvHeap.Get());
		if (m_SamplerHeap) m_Device->RetireNativeResourceForFrame(m_SamplerHeap.Get());
		for (const auto &view : m_Views)
			if (view.Heap) m_Device->RetireNativeResourceForFrame(view.Heap.Get());
	}

	uint32_t D3D12Texture::GetSubresourceIndex(int mipLevel, int layer, int plane) const
	{
		if (m_Desc.Type == TextureType::TEXTURE_3D) return static_cast<uint32_t>(mipLevel);
		return static_cast<uint32_t>(mipLevel + layer * static_cast<int>(m_MipCount)
			+ plane * static_cast<int>(m_MipCount * m_LayerCount));
	}

	D3D12_RESOURCE_STATES D3D12Texture::GetState(uint32_t subresource) const
	{
		return subresource < m_States.size() ? m_States[subresource] : D3D12_RESOURCE_STATE_COMMON;
	}

	void D3D12Texture::Transition(ID3D12GraphicsCommandList *commands, uint32_t subresource,
		D3D12_RESOURCE_STATES state)
	{
		if (commands == nullptr || !m_Resource || subresource >= m_States.size() || m_States[subresource] == state)
			return;
		RecordTransition(commands, m_Resource.Get(), subresource, m_States[subresource], state);
		m_States[subresource] = state;
	}

	void D3D12Texture::TransitionAll(ID3D12GraphicsCommandList *commands, D3D12_RESOURCE_STATES state)
	{
		if (commands == nullptr || !m_Resource || m_States.empty()) return;
		const D3D12_RESOURCE_STATES previous = m_States.front();
		const bool uniform = std::all_of(m_States.begin(), m_States.end(),
			[previous](D3D12_RESOURCE_STATES current) { return current == previous; });
		if (uniform)
		{
			if (previous != state)
			{
				RecordTransition(commands, m_Resource.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, previous, state);
				std::fill(m_States.begin(), m_States.end(), state);
			}
			return;
		}
		for (uint32_t subresource = 0; subresource < m_States.size(); ++subresource)
			Transition(commands, subresource, state);
	}

	void D3D12Texture::UavBarrier(ID3D12GraphicsCommandList *commands, uint32_t subresource)
	{
		if (commands == nullptr || !m_Resource) return;
		(void)subresource;
		D3D12_RESOURCE_BARRIER barrier = {};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
		barrier.UAV.pResource = m_Resource.Get();
		commands->ResourceBarrier(1, &barrier);
	}

	bool D3D12Texture::CreateWholeView()
	{
		D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
		view.Format = D3D12EnumMap::ShaderResourceFormat(m_Desc.Format);
		view.ViewDimension = D3D12EnumMap::TextureViewDimension(m_Desc.Type);
		view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		switch (m_Desc.Type)
		{
		case TextureType::TEXTURE_1D:
			view.Texture1D.MipLevels = m_MipCount;
			break;
		case TextureType::TEXTURE_2D_ARRAY:
			view.Texture2DArray.MipLevels = m_MipCount;
			view.Texture2DArray.ArraySize = m_LayerCount;
			break;
		case TextureType::TEXTURE_CUBE_MAP:
			view.TextureCube.MipLevels = m_MipCount;
			break;
		case TextureType::TEXTURE_3D:
			view.Texture3D.MipLevels = m_MipCount;
			break;
		default:
			view.Texture2D.MipLevels = m_MipCount;
			break;
		}
		m_Device->GetNativeDevice()->CreateShaderResourceView(m_Resource.Get(), &view,
			m_SrvHeap->GetCPUDescriptorHandleForHeapStart());
		return true;
	}

	D3D12_CPU_DESCRIPTOR_HANDLE D3D12Texture::CreateView(int mipLevel, int layer)
	{
		for (const auto &entry : m_Views)
			if (entry.MipLevel == mipLevel && entry.Layer == layer) return entry.Handle;
		if (mipLevel >= static_cast<int>(m_MipCount) || mipLevel < -1 || layer < -1
			|| layer >= static_cast<int>(m_LayerCount)
			|| (m_Desc.Type == TextureType::TEXTURE_3D && layer >= 0))
			return {};

		auto heap = CreateCpuHeap(m_Device->GetNativeDevice(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1);
		if (!heap) return {};
		D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
		view.Format = D3D12EnumMap::ShaderResourceFormat(m_Desc.Format);
		view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		const unsigned int firstMip = mipLevel >= 0 ? static_cast<unsigned int>(mipLevel) : 0;
		const unsigned int mipLevels = mipLevel >= 0 ? 1 : m_MipCount;
		if (layer >= 0 && m_Desc.Type != TextureType::TEXTURE_1D)
		{
			if (m_Desc.Type == TextureType::TEXTURE_2D_ARRAY || m_Desc.Type == TextureType::TEXTURE_CUBE_MAP)
			{
				view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
				view.Texture2DArray.MostDetailedMip = firstMip;
				view.Texture2DArray.MipLevels = mipLevels;
				view.Texture2DArray.FirstArraySlice = static_cast<UINT>(layer);
				view.Texture2DArray.ArraySize = 1;
			}
			else
			{
				view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
				view.Texture2D.MostDetailedMip = firstMip;
				view.Texture2D.MipLevels = mipLevels;
			}
		}
		else
		{
			view.ViewDimension = D3D12EnumMap::TextureViewDimension(m_Desc.Type);
			switch (m_Desc.Type)
			{
			case TextureType::TEXTURE_1D:
				view.Texture1D.MostDetailedMip = firstMip;
				view.Texture1D.MipLevels = mipLevels;
				break;
			case TextureType::TEXTURE_2D_ARRAY:
				view.Texture2DArray.MostDetailedMip = firstMip;
				view.Texture2DArray.MipLevels = mipLevels;
				view.Texture2DArray.ArraySize = m_LayerCount;
				break;
			case TextureType::TEXTURE_CUBE_MAP:
				view.TextureCube.MostDetailedMip = firstMip;
				view.TextureCube.MipLevels = mipLevels;
				break;
			case TextureType::TEXTURE_3D:
				view.Texture3D.MostDetailedMip = firstMip;
				view.Texture3D.MipLevels = mipLevels;
				break;
			default:
				view.Texture2D.MostDetailedMip = firstMip;
				view.Texture2D.MipLevels = mipLevels;
				break;
			}
		}
		if (layer >= 0 && m_Desc.Type == TextureType::TEXTURE_1D)
		{
			view.Texture1D.MostDetailedMip = firstMip;
			view.Texture1D.MipLevels = mipLevels;
		}
		ViewEntry entry;
		entry.MipLevel = mipLevel;
		entry.Layer = layer;
		entry.Heap = heap;
		entry.Handle = heap->GetCPUDescriptorHandleForHeapStart();
		m_Device->GetNativeDevice()->CreateShaderResourceView(m_Resource.Get(), &view, entry.Handle);
		m_Views.push_back(std::move(entry));
		return m_Views.back().Handle;
	}

	D3D12_CPU_DESCRIPTOR_HANDLE D3D12Texture::GetShaderResourceView(int mipLevel, int layer)
	{
		if (mipLevel == -1 && layer == -1 && m_SrvHeap)
			return m_SrvHeap->GetCPUDescriptorHandleForHeapStart();
		return CreateView(mipLevel, layer);
	}

	void D3D12Texture::ApplySampler(const RHISamplerDesc &sampler)
	{
		const RHISamplerDesc &current = m_Desc.Sampler;
		if (m_SamplerHandle.ptr != 0 && current.Filter == sampler.Filter && current.Wrap == sampler.Wrap
			&& current.ShadowCompare == sampler.ShadowCompare && current.BaseMipLevel == sampler.BaseMipLevel
			&& current.MaxMipLevel == sampler.MaxMipLevel
			&& current.BorderColor.r == sampler.BorderColor.r && current.BorderColor.g == sampler.BorderColor.g
			&& current.BorderColor.b == sampler.BorderColor.b && current.BorderColor.a == sampler.BorderColor.a)
			return;
		if (m_SamplerHandle.ptr != 0)
		{
			auto replacement = CreateCpuHeap(m_Device->GetNativeDevice(), D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1);
			if (!replacement) return;
			m_Device->RetireNativeResourceForFrame(m_SamplerHeap.Get());
			m_SamplerHeap = replacement;
		}
		if (!m_SamplerHeap) return;
		D3D12_SAMPLER_DESC native = {};
		native.Filter = D3D12EnumMap::SamplerFilter(sampler.Filter, sampler.ShadowCompare);
		native.AddressU = D3D12EnumMap::SamplerWrap(sampler.Wrap);
		native.AddressV = native.AddressU;
		native.AddressW = native.AddressU;
		native.ComparisonFunc = sampler.ShadowCompare ? D3D12_COMPARISON_FUNC_LESS : D3D12_COMPARISON_FUNC_NEVER;
		native.BorderColor[0] = sampler.BorderColor.r;
		native.BorderColor[1] = sampler.BorderColor.g;
		native.BorderColor[2] = sampler.BorderColor.b;
		native.BorderColor[3] = sampler.BorderColor.a;
		native.MinLOD = static_cast<float>(std::max(0, std::min(sampler.BaseMipLevel, static_cast<int>(m_MipCount) - 1)));
		const int maxMip = sampler.MaxMipLevel >= 0
			? std::min(sampler.MaxMipLevel, static_cast<int>(m_MipCount) - 1) : static_cast<int>(m_MipCount) - 1;
		native.MaxLOD = static_cast<float>(std::max(static_cast<int>(native.MinLOD), maxMip));
		native.MaxAnisotropy = 1;
		m_Device->GetNativeDevice()->CreateSampler(&native, m_SamplerHeap->GetCPUDescriptorHandleForHeapStart());
		m_SamplerHandle = m_SamplerHeap->GetCPUDescriptorHandleForHeapStart();
		m_Desc.Sampler = sampler;
	}

	bool D3D12Texture::Upload(const void *data, size_t size, int mipLevel, int layer)
	{
		const RHITextureLevelUpload level = { data, size, mipLevel, layer };
		return UploadLevels(&level, 1);
	}

	bool D3D12Texture::UploadLevels(const RHITextureLevelUpload *levels, size_t count)
	{
		if (count == 0) return true;
		if (levels == nullptr || !m_Resource) return false;
		struct Prepared
		{
			uint32_t Subresource = 0;
			int ZSlice = 0;
			D3D12_PLACED_SUBRESOURCE_FOOTPRINT Footprint = {};
			UINT NumRows = 0;
			UINT64 RowSize = 0;
			UINT64 TotalBytes = 0;
			std::vector<unsigned char> Payload;
		};
		std::vector<Prepared> prepared;
		const D3D12_RESOURCE_DESC nativeDesc = m_Resource->GetDesc();
		const TextureFormat storageFormat = D3D12EnumMap::ExpandTo4Channels(m_Desc.Format);
		const unsigned int edge = D3D12EnumMap::BlockEdge(m_Desc.Format);
		const unsigned int sourceBytes = D3D12EnumMap::BytesPerBlock(m_Desc.Format);
		const unsigned int destBytes = D3D12EnumMap::BytesPerBlock(storageFormat);
		if (sourceBytes == 0 || destBytes == 0) return false;
		UINT64 uploadBytes = 0;
		for (size_t levelIndex = 0; levelIndex < count; ++levelIndex)
		{
			const RHITextureLevelUpload &level = levels[levelIndex];
			if (level.Data == nullptr || level.Size == 0 || level.MipLevel < 0
				|| level.MipLevel >= static_cast<int>(m_MipCount))
				return false;
			const unsigned int width = std::max(1, m_Desc.Width >> level.MipLevel);
			const unsigned int height = std::max(1, m_Desc.Height >> level.MipLevel);
			const unsigned int depth = std::max(1, m_Desc.Depth >> level.MipLevel);
			if (m_Desc.Type == TextureType::TEXTURE_3D)
			{
				if (level.Layer >= static_cast<int>(depth)) return false;
			}
			else if (level.Layer >= static_cast<int>(m_LayerCount)) return false;
			const unsigned int blocksX = (width + edge - 1) / edge;
			const unsigned int blocksY = (height + edge - 1) / edge;
			const size_t sourceImageBytes = static_cast<size_t>(blocksX) * blocksY * sourceBytes;
			const size_t destImageBytes = static_cast<size_t>(blocksX) * blocksY * destBytes;
			const unsigned int slices = level.Layer >= 0 ? 1
				: (m_Desc.Type == TextureType::TEXTURE_3D ? depth : m_LayerCount);
			if (level.Size < sourceImageBytes * slices)
			{
				FURYW << "D3D12 texture upload is too small: " << m_Desc.Name;
				return false;
			}
			const auto *source = static_cast<const unsigned char *>(level.Data);
			for (unsigned int slice = 0; slice < slices; ++slice)
			{
				Prepared item;
				const int layer = level.Layer >= 0 ? level.Layer : static_cast<int>(slice);
				item.ZSlice = m_Desc.Type == TextureType::TEXTURE_3D ? layer : 0;
				item.Subresource = GetSubresourceIndex(level.MipLevel,
					m_Desc.Type == TextureType::TEXTURE_3D ? 0 : layer);
				item.Payload.resize(destImageBytes);
				const unsigned char *src = source + static_cast<size_t>(slice) * sourceImageBytes;
				if (storageFormat != m_Desc.Format)
				{
					unsigned char *dst = item.Payload.data();
					const size_t blocks = static_cast<size_t>(blocksX) * blocksY;
					for (size_t block = 0; block < blocks; ++block, src += sourceBytes, dst += destBytes)
					{
						std::memcpy(dst, src, sourceBytes);
						if (storageFormat == TextureFormat::RGBA32F)
						{
							const float one = 1.0f;
							std::memcpy(dst + sourceBytes, &one, sizeof(one));
						}
						else if (storageFormat == TextureFormat::RGBA16F)
						{
							const unsigned short one = 0x3C00;
							std::memcpy(dst + sourceBytes, &one, sizeof(one));
						}
						else
							std::memset(dst + sourceBytes, 0xFF, destBytes - sourceBytes);
					}
				}
				else
					std::memcpy(item.Payload.data(), src, destImageBytes);
				uploadBytes = (uploadBytes + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1)
					& ~static_cast<UINT64>(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
				m_Device->GetNativeDevice()->GetCopyableFootprints(&nativeDesc, item.Subresource, 1,
					uploadBytes, &item.Footprint, &item.NumRows, &item.RowSize, &item.TotalBytes);
				if (m_Desc.Type == TextureType::TEXTURE_3D)
				{
					item.Footprint.Footprint.Depth = 1;
					item.TotalBytes = item.Footprint.Footprint.RowPitch * item.NumRows;
				}
				uploadBytes = item.Footprint.Offset + item.TotalBytes;
				prepared.push_back(std::move(item));
			}
		}
		if (prepared.empty()) return true;

		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = D3D12_HEAP_TYPE_UPLOAD;
		D3D12_RESOURCE_DESC uploadDesc = {};
		uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		uploadDesc.Width = std::max<UINT64>(uploadBytes, 1);
		uploadDesc.Height = 1;
		uploadDesc.DepthOrArraySize = 1;
		uploadDesc.MipLevels = 1;
		uploadDesc.SampleDesc.Count = 1;
		uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		Microsoft::WRL::ComPtr<ID3D12Resource> upload;
		if (FAILED(m_Device->GetNativeDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
			&uploadDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload))))
			return false;
		D3D12_RANGE readRange = { 0, 0 };
		void *mapped = nullptr;
		if (FAILED(upload->Map(0, &readRange, &mapped)) || mapped == nullptr) return false;
		for (const auto &item : prepared)
		{
			const size_t rowBytes = static_cast<size_t>(item.RowSize);
			const size_t rowsPerSlice = item.NumRows;
			for (unsigned int z = 0; z < item.Footprint.Footprint.Depth; ++z)
				for (unsigned int row = 0; row < item.NumRows; ++row)
				{
					const size_t sourceOffset = (static_cast<size_t>(z) * rowsPerSlice + row) * rowBytes;
					const UINT64 destOffset = item.Footprint.Offset
						+ (static_cast<UINT64>(z) * rowsPerSlice + row) * item.Footprint.Footprint.RowPitch;
					std::memcpy(static_cast<unsigned char *>(mapped) + destOffset,
						item.Payload.data() + sourceOffset, rowBytes);
				}
		}
		upload->Unmap(0, nullptr);
		upload->SetName(L"Fury.D3D12.TextureUpload");

		std::set<uint32_t> subresources;
		for (const auto &item : prepared) subresources.insert(item.Subresource);
		const bool recorded = m_Device->RecordResourceCommands(
			[this, &prepared, &subresources, upload](ID3D12GraphicsCommandList *commands) {
				for (uint32_t subresource : subresources)
					RecordTransition(commands, m_Resource.Get(), subresource,
						m_States[subresource], D3D12_RESOURCE_STATE_COPY_DEST);
				for (const auto &item : prepared)
				{
					D3D12_TEXTURE_COPY_LOCATION source = {};
					source.pResource = upload.Get();
					source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
					source.PlacedFootprint = item.Footprint;
					D3D12_TEXTURE_COPY_LOCATION dest = {};
					dest.pResource = m_Resource.Get();
					dest.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
					dest.SubresourceIndex = item.Subresource;
					commands->CopyTextureRegion(&dest, 0, 0, static_cast<UINT>(item.ZSlice), &source, nullptr);
				}
				for (uint32_t subresource : subresources)
					RecordTransition(commands, m_Resource.Get(), subresource,
						D3D12_RESOURCE_STATE_COPY_DEST, m_States[subresource]);
			});
		if (!recorded) return false;
		m_Device->RetireNativeResourceForFrame(upload.Get());
		return true;
	}

	void D3D12Texture::UploadFloat32(const float *data, size_t componentCount, int mipLevel, int layer)
	{
		if (data == nullptr || componentCount == 0 || !IsFloatFormat(m_Desc.Format)) return;
		if (!IsHalfFormat(m_Desc.Format))
		{
			(void)Upload(data, componentCount * sizeof(float), mipLevel, layer);
			return;
		}
		std::vector<unsigned short> half(componentCount);
		for (size_t index = 0; index < componentCount; ++index) half[index] = FloatToHalf(data[index]);
		(void)Upload(half.data(), half.size() * sizeof(unsigned short), mipLevel, layer);
	}
}

#endif // FURY_RHI_D3D12
