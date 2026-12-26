#ifndef _FURY_D3D12_MIP_GENERATION_H_
#define _FURY_D3D12_MIP_GENERATION_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <wrl/client.h>

#include <map>
#include <mutex>
#include <vector>

namespace fury
{
	class RHID3D12Device;
	class D3D12Texture;

	class FURY_API D3D12MipGenerator final
	{
	public:
		explicit D3D12MipGenerator(RHID3D12Device *device);
		~D3D12MipGenerator();

		D3D12MipGenerator(const D3D12MipGenerator &) = delete;
		D3D12MipGenerator &operator=(const D3D12MipGenerator &) = delete;

		bool GenerateMipmaps(D3D12Texture &texture);
		bool Blit(D3D12Texture &src, D3D12Texture &dst, int srcWidth, int srcHeight,
			int dstWidth, int dstHeight, bool linearFilter = false);

	private:
		struct FilterParams
		{
			float X = 0.0f;
			float Y = 0.0f;
			float Z = 0.0f;
			float W = 0.0f;
		};

		struct DrawStep
		{
			D3D12_CPU_DESCRIPTOR_HANDLE SrcSrv = {};
			uint32_t SrcSubresource = 0;
			uint32_t DstSubresource = 0;
			D3D12_RTV_DIMENSION RtvDim = D3D12_RTV_DIMENSION_TEXTURE2D;
			DXGI_FORMAT RtvFormat = DXGI_FORMAT_UNKNOWN;
			UINT MipSlice = 0;
			UINT FirstSlice = 0;
			UINT SliceCount = 1;
			int DstWidth = 0;
			int DstHeight = 0;
			int Variant = 0;
			FilterParams Params;
		};

		ID3D12RootSignature *GetOrCreateRootSignature();
		ID3D12PipelineState *GetOrCreatePipeline(int variant, DXGI_FORMAT rtvFormat);
		bool SupportsColorRenderTarget(DXGI_FORMAT format) const;
		bool RecordGraphics(D3D12Texture &srcTexture, D3D12Texture &dstTexture,
			const std::vector<DrawStep> &steps);

		RHID3D12Device *m_Device = nullptr;
		std::mutex m_PipelineMutex;
		Microsoft::WRL::ComPtr<ID3D12RootSignature> m_RootSignature;
		std::map<uint64_t, Microsoft::WRL::ComPtr<ID3D12PipelineState>> m_Pipelines;
	};
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_MIP_GENERATION_H_
