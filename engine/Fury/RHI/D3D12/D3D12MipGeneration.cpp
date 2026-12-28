#include "Fury/RHI/D3D12/D3D12MipGeneration.h"

#if FURY_RHI_D3D12

#include "Fury/Log.h"
#include "Fury/RHI/D3D12/D3D12EnumMap.h"
#include "Fury/RHI/D3D12/D3D12MipGenerationDxil.h"
#include "Fury/RHI/D3D12/D3D12Textures.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"

#include <algorithm>
#include <vector>

namespace fury
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		ComPtr<ID3D12DescriptorHeap> CreateCpuHeap(ID3D12Device *device,
			D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t count, bool shaderVisible = false)
		{
			D3D12_DESCRIPTOR_HEAP_DESC desc = {};
			desc.Type = type;
			desc.NumDescriptors = count;
			desc.Flags = shaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE
				: D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
			ComPtr<ID3D12DescriptorHeap> heap;
			return SUCCEEDED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap))) ? heap : nullptr;
		}

		D3D12_CPU_DESCRIPTOR_HANDLE OffsetCpu(D3D12_CPU_DESCRIPTOR_HANDLE base, uint32_t stride, uint32_t index)
		{
			base.ptr += static_cast<SIZE_T>(stride) * index;
			return base;
		}

		D3D12_GPU_DESCRIPTOR_HANDLE OffsetGpu(D3D12_GPU_DESCRIPTOR_HANDLE base, uint32_t stride, uint32_t index)
		{
			base.ptr += static_cast<UINT64>(stride) * index;
			return base;
		}

		bool IsUncompressedColor(TextureFormat format)
		{
			return format != TextureFormat::UNKNOW && format != TextureFormat::R32UI
				&& !D3D12EnumMap::IsDepthFormat(format) && D3D12EnumMap::BlockEdge(format) == 1
				&& D3D12EnumMap::PixelFormat(format) != DXGI_FORMAT_UNKNOWN;
		}
	}

	D3D12MipGenerator::D3D12MipGenerator(RHID3D12Device *device) : m_Device(device)
	{
	}

	D3D12MipGenerator::~D3D12MipGenerator()
	{
		if (m_Device == nullptr) return;
		for (auto &entry : m_Pipelines)
			if (entry.second) m_Device->RetireNativeResourceForFrame(entry.second.Get());
		m_Pipelines.clear();
		if (m_RootSignature) m_Device->RetireNativeResourceForFrame(m_RootSignature.Get());
		m_RootSignature.Reset();
	}

	ID3D12RootSignature *D3D12MipGenerator::GetOrCreateRootSignature()
	{
		if (m_RootSignature) return m_RootSignature.Get();
		ID3D12Device *device = m_Device->GetNativeDevice();
		if (device == nullptr) return nullptr;

		D3D12_DESCRIPTOR_RANGE srvRange = {};
		srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
		srvRange.NumDescriptors = 1;
		srvRange.BaseShaderRegister = 0;
		srvRange.RegisterSpace = 0;
		srvRange.OffsetInDescriptorsFromTableStart = 0;

		D3D12_ROOT_PARAMETER params[2] = {};
		params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		params[0].DescriptorTable.NumDescriptorRanges = 1;
		params[0].DescriptorTable.pDescriptorRanges = &srvRange;
		params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
		params[1].Constants.ShaderRegister = 0;
		params[1].Constants.RegisterSpace = 0;
		params[1].Constants.Num32BitValues = 4;
		params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

		D3D12_STATIC_SAMPLER_DESC samplers[2] = {};
		for (int i = 0; i < 2; ++i)
		{
			samplers[i].Filter = i == 0 ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
			samplers[i].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			samplers[i].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			samplers[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			samplers[i].MaxAnisotropy = 1;
			samplers[i].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
			samplers[i].MinLOD = 0.0f;
			samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
			samplers[i].ShaderRegister = static_cast<UINT>(i);
			samplers[i].RegisterSpace = 0;
			samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		}

		D3D12_ROOT_SIGNATURE_DESC rootDesc = {};
		rootDesc.NumParameters = 2;
		rootDesc.pParameters = params;
		rootDesc.NumStaticSamplers = 2;
		rootDesc.pStaticSamplers = samplers;
		rootDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

		ComPtr<ID3DBlob> rootBlob, errorBlob;
		if (FAILED(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1_0,
			&rootBlob, &errorBlob)) || !rootBlob)
			return nullptr;
		if (FAILED(device->CreateRootSignature(0, rootBlob->GetBufferPointer(),
			rootBlob->GetBufferSize(), IID_PPV_ARGS(&m_RootSignature))))
			return nullptr;
		m_RootSignature->SetName(L"Fury.D3D12.MipFilterRootSignature");
		return m_RootSignature.Get();
	}

	ID3D12PipelineState *D3D12MipGenerator::GetOrCreatePipeline(int variant, DXGI_FORMAT rtvFormat)
	{
		const uint64_t key = (static_cast<uint64_t>(variant) << 32) | static_cast<uint32_t>(rtvFormat);
		auto found = m_Pipelines.find(key);
		if (found != m_Pipelines.end()) return found->second.Get();
		ID3D12RootSignature *rootSig = GetOrCreateRootSignature();
		ID3D12Device *device = m_Device->GetNativeDevice();
		if (rootSig == nullptr || device == nullptr) return nullptr;

		const uint8_t *psBytes = nullptr;
		size_t psSize = 0;
		switch (variant)
		{
		case 0:
			psBytes = D3D12MipShaderBytes::kMipPs2DDxil;
			psSize = sizeof(D3D12MipShaderBytes::kMipPs2DDxil);
			break;
		case 1:
			psBytes = D3D12MipShaderBytes::kMipPs2DArrayDxil;
			psSize = sizeof(D3D12MipShaderBytes::kMipPs2DArrayDxil);
			break;
		case 2:
			psBytes = D3D12MipShaderBytes::kMipPs3DDxil;
			psSize = sizeof(D3D12MipShaderBytes::kMipPs3DDxil);
			break;
		default:
			return nullptr;
		}

		D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
		psoDesc.pRootSignature = rootSig;
		psoDesc.VS.pShaderBytecode = D3D12MipShaderBytes::kMipVsDxil;
		psoDesc.VS.BytecodeLength = sizeof(D3D12MipShaderBytes::kMipVsDxil);
		psoDesc.PS.pShaderBytecode = psBytes;
		psoDesc.PS.BytecodeLength = psSize;
		psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
		psoDesc.SampleMask = UINT_MAX;
		psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
		psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
		psoDesc.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
		psoDesc.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
		psoDesc.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
		psoDesc.RasterizerState.DepthClipEnable = TRUE;
		psoDesc.DepthStencilState.DepthEnable = FALSE;
		psoDesc.DepthStencilState.StencilEnable = FALSE;
		psoDesc.InputLayout = {};
		psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		psoDesc.NumRenderTargets = 1;
		psoDesc.RTVFormats[0] = rtvFormat;
		psoDesc.DSVFormat = DXGI_FORMAT_UNKNOWN;
		psoDesc.SampleDesc.Count = 1;

		ComPtr<ID3D12PipelineState> pipeline;
		if (FAILED(device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pipeline))) || !pipeline)
			return nullptr;
		pipeline->SetName(L"Fury.D3D12.MipFilterPso");
		auto inserted = m_Pipelines.emplace(key, std::move(pipeline));
		return inserted.first->second.Get();
	}

	bool D3D12MipGenerator::SupportsColorRenderTarget(DXGI_FORMAT format) const
	{
		if (m_Device == nullptr || m_Device->GetNativeDevice() == nullptr || format == DXGI_FORMAT_UNKNOWN)
			return false;
		D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {};
		support.Format = format;
		if (FAILED(m_Device->GetNativeDevice()->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,
			&support, sizeof(support))))
			return false;
		return (support.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET) != 0;
	}

	bool D3D12MipGenerator::RecordGraphics(D3D12Texture &srcTexture, D3D12Texture &dstTexture,
		const std::vector<DrawStep> &steps)
	{
		if (steps.empty() || m_Device == nullptr || m_Device->GetNativeDevice() == nullptr) return false;

		ID3D12RootSignature *rootSig = nullptr;
		std::vector<ID3D12PipelineState *> pipelines(steps.size(), nullptr);
		{
			std::lock_guard<std::mutex> lock(m_PipelineMutex);
			rootSig = GetOrCreateRootSignature();
			for (size_t i = 0; i < steps.size(); ++i)
			{
				pipelines[i] = GetOrCreatePipeline(steps[i].Variant, steps[i].RtvFormat);
				if (!pipelines[i]) return false;
			}
		}
		if (rootSig == nullptr) return false;

		ID3D12Device *device = m_Device->GetNativeDevice();
		const uint32_t count = static_cast<uint32_t>(steps.size());
		const uint32_t rtvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
		const uint32_t srvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		ComPtr<ID3D12DescriptorHeap> rtvHeap = CreateCpuHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, count);
		ComPtr<ID3D12DescriptorHeap> srvHeap = CreateCpuHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
			count, true);
		if (!rtvHeap || !srvHeap) return false;

		const D3D12_CPU_DESCRIPTOR_HANDLE rtvStart = rtvHeap->GetCPUDescriptorHandleForHeapStart();
		const D3D12_CPU_DESCRIPTOR_HANDLE srvCpuStart = srvHeap->GetCPUDescriptorHandleForHeapStart();
		const D3D12_GPU_DESCRIPTOR_HANDLE srvGpuStart = srvHeap->GetGPUDescriptorHandleForHeapStart();
		for (uint32_t i = 0; i < count; ++i)
		{
			const DrawStep &step = steps[i];
			D3D12_RENDER_TARGET_VIEW_DESC rtv = {};
			rtv.Format = step.RtvFormat;
			rtv.ViewDimension = step.RtvDim;
			switch (step.RtvDim)
			{
			case D3D12_RTV_DIMENSION_TEXTURE2DARRAY:
				rtv.Texture2DArray.MipSlice = step.MipSlice;
				rtv.Texture2DArray.FirstArraySlice = step.FirstSlice;
				rtv.Texture2DArray.ArraySize = step.SliceCount;
				break;
			case D3D12_RTV_DIMENSION_TEXTURE3D:
				rtv.Texture3D.MipSlice = step.MipSlice;
				rtv.Texture3D.FirstWSlice = step.FirstSlice;
				rtv.Texture3D.WSize = step.SliceCount;
				break;
			default:
				rtv.Texture2D.MipSlice = step.MipSlice;
				break;
			}
			device->CreateRenderTargetView(dstTexture.Get(), &rtv, OffsetCpu(rtvStart, rtvStride, i));
			device->CopyDescriptorsSimple(1, OffsetCpu(srvCpuStart, srvStride, i), step.SrcSrv,
				D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		}

		const bool sameTexture = &srcTexture == &dstTexture;
		std::vector<D3D12_RESOURCE_STATES> srcStates(srcTexture.GetSubresourceCount());
		for (size_t i = 0; i < srcStates.size(); ++i)
			srcStates[i] = srcTexture.GetState(static_cast<uint32_t>(i));
		std::vector<D3D12_RESOURCE_STATES> dstStates;
		if (!sameTexture)
		{
			dstStates.resize(dstTexture.GetSubresourceCount());
			for (size_t i = 0; i < dstStates.size(); ++i)
				dstStates[i] = dstTexture.GetState(static_cast<uint32_t>(i));
		}

		const bool recorded = m_Device->RecordResourceCommands(
			[srcTexturePtr = &srcTexture, dstTexturePtr = &dstTexture, sameTexture, steps, pipelines, rootSig,
				srvHeap, rtvStart, srvGpuStart, rtvStride, srvStride, srcStates, dstStates](
				ID3D12GraphicsCommandList *commands)
			{
				D3D12Texture &srcTex = *srcTexturePtr;
				D3D12Texture &dstTex = *dstTexturePtr;
				ID3D12DescriptorHeap *heaps[] = { srvHeap.Get() };
				commands->SetDescriptorHeaps(1, heaps);
				commands->SetGraphicsRootSignature(rootSig);
				commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

				for (size_t i = 0; i < steps.size(); ++i)
				{
					const DrawStep &step = steps[i];
					srcTex.Transition(commands, step.SrcSubresource, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
					dstTex.Transition(commands, step.DstSubresource, D3D12_RESOURCE_STATE_RENDER_TARGET);
					commands->SetPipelineState(pipelines[i]);
					const D3D12_CPU_DESCRIPTOR_HANDLE rtv = OffsetCpu(rtvStart, rtvStride, static_cast<uint32_t>(i));
					commands->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
					D3D12_VIEWPORT viewport = { 0.0f, 0.0f, static_cast<float>(step.DstWidth),
						static_cast<float>(step.DstHeight), 0.0f, 1.0f };
					D3D12_RECT scissor = { 0, 0, step.DstWidth, step.DstHeight };
					commands->RSSetViewports(1, &viewport);
					commands->RSSetScissorRects(1, &scissor);
					commands->SetGraphicsRootDescriptorTable(0, OffsetGpu(srvGpuStart, srvStride, static_cast<uint32_t>(i)));
					const float params[4] = { step.Params.X, step.Params.Y, step.Params.Z, step.Params.W };
					commands->SetGraphicsRoot32BitConstants(1, 4, params, 0);
					commands->DrawInstanced(3, 1, 0, 0);
				}

				for (size_t s = 0; s < srcStates.size(); ++s)
					srcTex.Transition(commands, static_cast<uint32_t>(s), srcStates[s]);
				if (!sameTexture)
					for (size_t s = 0; s < dstStates.size(); ++s)
						dstTex.Transition(commands, static_cast<uint32_t>(s), dstStates[s]);
			});
		m_Device->RetireNativeResourceForFrame(rtvHeap.Get());
		m_Device->RetireNativeResourceForFrame(srvHeap.Get());
		return recorded;
	}

	bool D3D12MipGenerator::GenerateMipmaps(D3D12Texture &texture)
	{
		if (m_Device == nullptr || m_Device->HasDeviceFailed() || texture.Get() == nullptr) return false;
		const auto &desc = texture.GetDesc();
		if (texture.GetMipCount() <= 1) return true;
		const DXGI_FORMAT rtvFormat = D3D12EnumMap::PixelFormat(desc.Format);
		if (desc.Type == TextureType::TEXTURE_1D || !IsUncompressedColor(desc.Format)
			|| !SupportsColorRenderTarget(rtvFormat)
			|| (texture.Get()->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) == 0)
		{
			FURYW << "D3D12 mip generation unsupported for texture '" << desc.Name << "'";
			return false;
		}

		std::vector<DrawStep> steps;
		const bool is2D = desc.Type == TextureType::TEXTURE_2D;
		const bool is3D = desc.Type == TextureType::TEXTURE_3D;
		for (unsigned int mip = 1; mip < texture.GetMipCount(); ++mip)
		{
			const int dstWidth = std::max(1, desc.Width >> mip);
			const int dstHeight = std::max(1, desc.Height >> mip);
			if (is3D)
			{
				const int depth = std::max(1, desc.Depth >> mip);
				const D3D12_CPU_DESCRIPTOR_HANDLE srv = texture.GetShaderResourceView(static_cast<int>(mip) - 1, -1);
				if (srv.ptr == 0) return false;
				for (int slice = 0; slice < depth; ++slice)
				{
					DrawStep step;
					step.SrcSrv = srv;
					step.SrcSubresource = texture.GetSubresourceIndex(static_cast<int>(mip) - 1, 0);
					step.DstSubresource = texture.GetSubresourceIndex(static_cast<int>(mip), 0);
					step.RtvDim = D3D12_RTV_DIMENSION_TEXTURE3D;
					step.RtvFormat = rtvFormat;
					step.MipSlice = mip;
					step.FirstSlice = static_cast<UINT>(slice);
					step.SliceCount = 1;
					step.DstWidth = dstWidth;
					step.DstHeight = dstHeight;
					step.Variant = 2;
					step.Params.X = (static_cast<float>(slice) + 0.5f) / static_cast<float>(depth);
					steps.push_back(step);
				}
			}
			else
			{
				for (unsigned int layer = 0; layer < texture.GetLayerCount(); ++layer)
				{
					const D3D12_CPU_DESCRIPTOR_HANDLE srv = texture.GetShaderResourceView(
						static_cast<int>(mip) - 1, is2D ? -1 : static_cast<int>(layer));
					if (srv.ptr == 0) return false;
					DrawStep step;
					step.SrcSrv = srv;
					step.SrcSubresource = texture.GetSubresourceIndex(static_cast<int>(mip) - 1, static_cast<int>(layer));
					step.DstSubresource = texture.GetSubresourceIndex(static_cast<int>(mip), static_cast<int>(layer));
					step.RtvDim = is2D ? D3D12_RTV_DIMENSION_TEXTURE2D : D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
					step.RtvFormat = rtvFormat;
					step.MipSlice = mip;
					step.FirstSlice = layer;
					step.SliceCount = 1;
					step.DstWidth = dstWidth;
					step.DstHeight = dstHeight;
					step.Variant = is2D ? 0 : 1;
					steps.push_back(step);
				}
			}
		}
		return RecordGraphics(texture, texture, steps);
	}

	bool D3D12MipGenerator::Blit(D3D12Texture &src, D3D12Texture &dst, int srcWidth, int srcHeight,
		int dstWidth, int dstHeight, bool linearFilter)
	{
		if (m_Device == nullptr || m_Device->HasDeviceFailed() || src.Get() == nullptr || dst.Get() == nullptr)
			return false;
		const auto &srcDesc = src.GetDesc();
		const auto &dstDesc = dst.GetDesc();
		if (srcWidth <= 0 || srcHeight <= 0 || dstWidth <= 0 || dstHeight <= 0
			|| srcWidth > srcDesc.Width || srcHeight > srcDesc.Height
			|| dstWidth > dstDesc.Width || dstHeight > dstDesc.Height
			|| D3D12EnumMap::BlockEdge(srcDesc.Format) != 1 || D3D12EnumMap::BlockEdge(dstDesc.Format) != 1)
			return false;

		const bool sameFormat = D3D12EnumMap::ResourceFormat(srcDesc.Format)
			== D3D12EnumMap::ResourceFormat(dstDesc.Format);
		const bool exactSize = srcWidth == dstWidth && srcHeight == dstHeight;
		const bool depth = D3D12EnumMap::IsDepthFormat(srcDesc.Format);
		if (exactSize && sameFormat)
		{
			if (srcDesc.Type != dstDesc.Type || srcDesc.Depth != dstDesc.Depth) return false;
			if (&src == &dst) return true;
			const bool is3D = srcDesc.Type == TextureType::TEXTURE_3D;
			const bool fullExtent = srcWidth == srcDesc.Width && srcHeight == srcDesc.Height;
			if (is3D && !fullExtent) return false;
			std::vector<uint32_t> srcSubs, dstSubs;
			const unsigned int layers = is3D ? 1 : src.GetLayerCount();
			const unsigned int planes = D3D12EnumMap::IsStencilFormat(srcDesc.Format) ? 2 : 1;
			for (unsigned int plane = 0; plane < planes; ++plane)
				for (unsigned int layer = 0; layer < layers; ++layer)
				{
					srcSubs.push_back(src.GetSubresourceIndex(0, is3D ? 0 : static_cast<int>(layer), static_cast<int>(plane)));
					dstSubs.push_back(dst.GetSubresourceIndex(0, is3D ? 0 : static_cast<int>(layer), static_cast<int>(plane)));
				}
			std::vector<D3D12_RESOURCE_STATES> srcBefore(srcSubs.size()), dstBefore(dstSubs.size());
			for (size_t i = 0; i < srcSubs.size(); ++i)
			{
				srcBefore[i] = src.GetState(srcSubs[i]);
				dstBefore[i] = dst.GetState(dstSubs[i]);
			}
			return m_Device->RecordResourceCommands(
				[&src, &dst, srcSubs, dstSubs, srcBefore, dstBefore, srcWidth, srcHeight, fullExtent](
					ID3D12GraphicsCommandList *commands)
				{
					for (size_t i = 0; i < srcSubs.size(); ++i)
					{
						src.Transition(commands, srcSubs[i], D3D12_RESOURCE_STATE_COPY_SOURCE);
						dst.Transition(commands, dstSubs[i], D3D12_RESOURCE_STATE_COPY_DEST);
					}
					for (size_t i = 0; i < srcSubs.size(); ++i)
					{
						D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
						srcLoc.pResource = src.Get();
						srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
						srcLoc.SubresourceIndex = srcSubs[i];
						D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
						dstLoc.pResource = dst.Get();
						dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
						dstLoc.SubresourceIndex = dstSubs[i];
						const D3D12_BOX box = { 0, 0, 0, static_cast<UINT>(srcWidth),
							static_cast<UINT>(srcHeight), 1 };
						commands->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, fullExtent ? nullptr : &box);
					}
					for (size_t i = 0; i < srcSubs.size(); ++i)
					{
						src.Transition(commands, srcSubs[i], srcBefore[i]);
						dst.Transition(commands, dstSubs[i], dstBefore[i]);
					}
				});
		}

		const DXGI_FORMAT rtvFormat = D3D12EnumMap::PixelFormat(dstDesc.Format);
		if (depth || D3D12EnumMap::IsDepthFormat(dstDesc.Format)
			|| !IsUncompressedColor(srcDesc.Format) || !IsUncompressedColor(dstDesc.Format)
			|| srcDesc.Type != TextureType::TEXTURE_2D || dstDesc.Type != TextureType::TEXTURE_2D
			|| &src == &dst || !SupportsColorRenderTarget(rtvFormat)
			|| (dst.Get()->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) == 0)
			return false;

		DrawStep step;
		step.SrcSrv = src.GetShaderResourceView(0, -1);
		if (step.SrcSrv.ptr == 0) return false;
		step.SrcSubresource = src.GetSubresourceIndex(0, 0);
		step.DstSubresource = dst.GetSubresourceIndex(0, 0);
		step.RtvDim = D3D12_RTV_DIMENSION_TEXTURE2D;
		step.RtvFormat = rtvFormat;
		step.MipSlice = 0;
		step.FirstSlice = 0;
		step.SliceCount = 1;
		step.DstWidth = dstWidth;
		step.DstHeight = dstHeight;
		step.Variant = 0;
		step.Params.Y = linearFilter ? 0.0f : 1.0f;
		std::vector<DrawStep> steps(1, step);
		return RecordGraphics(src, dst, steps);
	}
}

#endif // FURY_RHI_D3D12
