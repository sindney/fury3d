#ifndef _FURY_D3D12_PIPELINES_H_
#define _FURY_D3D12_PIPELINES_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "Fury/RHI/D3D12/D3D12ShaderModules.h"
#include "Fury/RHI/RHIResources.h"
#include "Fury/RHI/RHITypes.h"

namespace fury
{
	class RHID3D12Device;

	// Fully resolved D3D12 input element plus RHI stream stride/constant-fill info.
	struct D3D12ResolvedInputElement
	{
		std::string SemanticName;
		uint32_t SemanticIndex = 0;
		DXGI_FORMAT Format = DXGI_FORMAT_UNKNOWN;
		uint32_t InputSlot = 0;
		uint32_t AlignedByteOffset = 0;
		D3D12_INPUT_CLASSIFICATION InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
		uint32_t InstanceDataStepRate = 0;
		uint32_t Stride = 0;
		bool ConstantFill = false;

		bool operator<(const D3D12ResolvedInputElement &o) const
		{
			return std::tie(SemanticName, SemanticIndex, Format, InputSlot, AlignedByteOffset,
				InputSlotClass, InstanceDataStepRate, Stride, ConstantFill)
				< std::tie(o.SemanticName, o.SemanticIndex, o.Format, o.InputSlot, o.AlignedByteOffset,
					o.InputSlotClass, o.InstanceDataStepRate, o.Stride, o.ConstantFill);
		}

		bool operator==(const D3D12ResolvedInputElement &o) const
		{
			return !(*this < o) && !(o < *this);
		}
	};

	struct D3D12InputSlotInfo
	{
		uint32_t InputSlot = 0;
		uint32_t Stride = 0;
		uint32_t InstanceDataStepRate = 0;
		bool PerInstance = false;
		bool ConstantFill = false;
	};

	// Per-draw graphics state overrides plus render-target output identity.
	struct FURY_API D3D12PsoStateKey
	{
		bool Offscreen = false;
		uint32_t NumRenderTargets = 1;
		std::array<DXGI_FORMAT, D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT> RtvFormats;
		DXGI_FORMAT DsvFormat = DXGI_FORMAT_UNKNOWN;
		uint32_t SampleCount = 1;
		uint32_t SampleQuality = 0;

		BlendMode Blend = BlendMode::REPLACE;
		std::array<bool, D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT> BlendEnabled;
		bool ColorWrite = true;
		std::array<uint8_t, D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT> ColorWriteMasks;
		CompareMode DepthFunc = CompareMode::LESS;
		bool DepthTest = true;
		bool DepthWrite = true;
		CullMode Cull = CullMode::BACK;
		RHIPrimitiveMode Primitive = RHIPrimitiveMode::TRIANGLES;
		RHIFillMode Fill = RHIFillMode::SOLID;
		int32_t DepthBias = 0;
		float SlopeScaledDepthBias = 0.0f;
		float DepthBiasClamp = 0.0f;

		// Uses VertexAttributes instead of desc.VertexAttributes when true.
		bool OverrideVertexAttributes = false;
		std::vector<RHIVertexAttribute> VertexAttributes;

		D3D12PsoStateKey();
		explicit D3D12PsoStateKey(const RHIGraphicsPipelineDesc &desc);

		void SetFromDesc(const RHIGraphicsPipelineDesc &desc);
		void SetColorTargets(std::initializer_list<DXGI_FORMAT> formats);
		void SetColorTargets(const std::vector<DXGI_FORMAT> &formats);
		void SetBlendMode(BlendMode mode);
		void SetDepthState(CompareMode func, bool test, bool write);
		void SetColorWrite(bool enabled);
		void SetDepthBias(float factor, float units);

		bool operator<(const D3D12PsoStateKey &o) const;
		bool operator==(const D3D12PsoStateKey &o) const { return !(*this < o) && !(o < *this); }
	};

	FURY_API bool BuildD3D12ResolvedInputs(const D3D12ShaderModuleRef &module,
		const std::vector<RHIVertexAttribute> &attributes,
		std::vector<D3D12ResolvedInputElement> &outElements,
		std::vector<D3D12InputSlotInfo> *outSlots, std::string &error);

	// Returned SemanticName pointers reference elements strings; keep elements alive until PSO creation returns.
	FURY_API std::vector<D3D12_INPUT_ELEMENT_DESC> MakeD3D12InputElementDescs(
		const std::vector<D3D12ResolvedInputElement> &elements);

	// Lazy, mutex-guarded PSO cache; returned ComPtrs keep PSOs alive past Clear/destruction.
	class FURY_API D3D12PipelineCache
	{
	public:

		D3D12PipelineCache();
		explicit D3D12PipelineCache(ID3D12Device *device);
		explicit D3D12PipelineCache(RHID3D12Device *device);
		~D3D12PipelineCache();

		D3D12PipelineCache(const D3D12PipelineCache &) = delete;
		D3D12PipelineCache &operator=(const D3D12PipelineCache &) = delete;

		bool SetDevice(ID3D12Device *device);
		bool SetDevice(RHID3D12Device *device);
		ID3D12Device *GetDevice() const;

		Microsoft::WRL::ComPtr<ID3D12PipelineState> GetOrCreateGraphics(
			const D3D12ShaderModuleRef &module, const RHIGraphicsPipelineDesc &desc,
			const D3D12PsoStateKey &stateKey, std::string *error = nullptr);

		Microsoft::WRL::ComPtr<ID3D12PipelineState> GetOrCreateCompute(
			const D3D12ShaderModuleRef &module, std::string *error = nullptr);

		size_t GetCachedGraphicsCount() const;
		size_t GetCachedComputeCount() const;
		std::string GetLastError() const;

		// Callers retaining PSOs past cache teardown hold the ComPtrs themselves.
		void Clear();

	private:

		struct Impl;

		std::unique_ptr<Impl> m_Impl;
	};

	class FURY_API D3D12GraphicsPipeline : public RHIGraphicsPipeline
	{
	public:

		D3D12GraphicsPipeline(const RHIGraphicsPipelineDesc &desc,
			const D3D12ShaderModuleRef &shaders);
		D3D12GraphicsPipeline(const RHIGraphicsPipelineDesc &desc,
			const D3D12ShaderModuleRef &shaders, ID3D12Device *device);
		~D3D12GraphicsPipeline() override = default;

		const RHIGraphicsPipelineDesc &GetDesc() const override { return m_Desc; }

		RHIShaderModuleRef GetShaders() const override { return m_Shaders; }

		const D3D12ShaderModuleRef &GetD3D12Shaders() const { return m_Shaders; }

		// State desc defaults without target formats or orientation.
		D3D12PsoStateKey GetBaseState() const { return D3D12PsoStateKey(m_Desc); }

		// Normal PSO uses frontCounterClockwise=true; offscreen uses false and the offscreen VS variant.
		ID3D12PipelineState *GetNativePso(const D3D12PsoStateKey &state,
			ID3D12Device *device = nullptr, std::string *error = nullptr);

		ID3D12PipelineState *GetNormalPso(const D3D12PsoStateKey &state,
			ID3D12Device *device = nullptr, std::string *error = nullptr);

		ID3D12PipelineState *GetOffscreenPso(const D3D12PsoStateKey &state,
			ID3D12Device *device = nullptr, std::string *error = nullptr);

		// Uses a shared cache (e.g. command-list or device cache) instead of the per-pipeline cache.
		ID3D12PipelineState *GetNativePso(D3D12PipelineCache &cache,
			const D3D12PsoStateKey &state, std::string *error = nullptr) const;

		// LINE_LOOP maps to LINESTRIP here; draw code closes the loop later.
		static D3D_PRIMITIVE_TOPOLOGY NativeTopology(RHIPrimitiveMode mode);

	private:

		RHIGraphicsPipelineDesc m_Desc;

		D3D12ShaderModuleRef m_Shaders;

		D3D12PipelineCache m_OwnCache;
	};

	using D3D12GraphicsPipelineRef = std::shared_ptr<D3D12GraphicsPipeline>;

	class FURY_API D3D12ComputePipeline
	{
	public:

		explicit D3D12ComputePipeline(const D3D12ShaderModuleRef &module);

		explicit D3D12ComputePipeline(const D3D12ShaderModuleRef &module, ID3D12Device *device);

		const D3D12ShaderModuleRef &GetModule() const { return m_Module; }

		RHIShaderModuleRef GetShaders() const { return m_Module; }

		ID3D12PipelineState *GetNativePso(ID3D12Device *device = nullptr, std::string *error = nullptr);

		ID3D12PipelineState *GetNativePso(D3D12PipelineCache &cache, std::string *error = nullptr) const;

	private:

		D3D12ShaderModuleRef m_Module;

		D3D12PipelineCache m_OwnCache;
	};

	using D3D12ComputePipelineRef = std::shared_ptr<D3D12ComputePipeline>;
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_PIPELINES_H_
