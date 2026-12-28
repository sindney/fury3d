#include "Fury/RHI/D3D12/D3D12Pipelines.h"

#if FURY_RHI_D3D12

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <string_view>
#include <utility>

#include "Fury/Log.h"
#include "Fury/RHI/D3D12/D3D12EnumMap.h"
#include "Fury/RHI/D3D12/D3D12Stats.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"

namespace fury
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		constexpr uint32_t kMaxColorAttachments = D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT;

		std::string FormatHresult(HRESULT hr)
		{
			char buf[16];
			std::snprintf(buf, sizeof(buf), "0x%08x", static_cast<unsigned int>(hr));
			return std::string(buf);
		}

		std::wstring Widen(const std::string &text)
		{
			return std::wstring(text.begin(), text.end());
		}

		bool IsUserVertexSemantic(const D3D12SidecarSemantic &s)
		{
			return s.systemValueType == 0 && !s.name.empty() && s.name.compare(0, 3, "SV_") != 0;
		}

		auto TieAttribute(const RHIVertexAttribute &v)
		{
			return std::tie(v.Name, v.Format, v.Offset, v.Stride, v.Divisor, v.Location,
				v.Stream, v.ConstantFill);
		}

		bool LessAttributes(const std::vector<RHIVertexAttribute> &a,
			const std::vector<RHIVertexAttribute> &b)
		{
			const size_t n = std::min(a.size(), b.size());
			for (size_t i = 0; i < n; ++i)
			{
				const auto ta = TieAttribute(a[i]);
				const auto tb = TieAttribute(b[i]);
				if (ta != tb) return ta < tb;
			}
			return a.size() < b.size();
		}

		bool EqualAttributes(const std::vector<RHIVertexAttribute> &a,
			const std::vector<RHIVertexAttribute> &b)
		{
			if (a.size() != b.size()) return false;
			for (size_t i = 0; i < a.size(); ++i)
				if (TieAttribute(a[i]) != TieAttribute(b[i])) return false;
			return true;
		}

		struct DxilView
		{
			const unsigned char *Data = nullptr;
			size_t Size = 0;
		};

		DxilView MakeDxilView(const std::vector<unsigned char> &bytes)
		{
			return DxilView{ bytes.empty() ? nullptr : bytes.data(), bytes.size() };
		}

		int CompareBytes(DxilView a, DxilView b)
		{
			const size_t common = std::min(a.Size, b.Size);
			if (common > 0)
			{
				const int cmp = std::memcmp(a.Data, b.Data, common);
				if (cmp != 0) return cmp;
			}
			if (a.Size != b.Size) return a.Size < b.Size ? -1 : 1;
			return 0;
		}

		struct GraphicsKeyView
		{
			DxilView Vs;
			DxilView Ps;
			std::string_view RootLayout;
			const std::vector<D3D12ResolvedInputElement> *Inputs = nullptr;
			const D3D12PsoStateKey *State = nullptr;
		};

		struct GraphicsCacheKey
		{
			std::vector<unsigned char> VsDxil;
			std::vector<unsigned char> PsDxil;
			std::string RootLayoutKey;
			std::vector<D3D12ResolvedInputElement> Inputs;
			D3D12PsoStateKey State;
		};

		GraphicsKeyView MakeGraphicsView(const GraphicsCacheKey &k)
		{
			return GraphicsKeyView{ MakeDxilView(k.VsDxil), MakeDxilView(k.PsDxil),
				std::string_view(k.RootLayoutKey), &k.Inputs, &k.State };
		}

		struct GraphicsKeyLess
		{
			using is_transparent = std::true_type;

			template <typename A, typename B>
			bool operator()(const A &a, const B &b) const
			{
				const GraphicsKeyView va = MakeView(a);
				const GraphicsKeyView vb = MakeView(b);
				int cmp = CompareBytes(va.Vs, vb.Vs);
				if (cmp != 0) return cmp < 0;
				cmp = CompareBytes(va.Ps, vb.Ps);
				if (cmp != 0) return cmp < 0;
				if (va.RootLayout != vb.RootLayout) return va.RootLayout < vb.RootLayout;
				if (*va.Inputs != *vb.Inputs) return *va.Inputs < *vb.Inputs;
				if (*va.State < *vb.State) return true;
				return false;
			}

			static GraphicsKeyView MakeView(const GraphicsCacheKey &k)
			{
				return fury::MakeGraphicsView(k);
			}

			static GraphicsKeyView MakeView(const GraphicsKeyView &v) { return v; }
		};

		struct ComputeCacheKey
		{
			std::vector<unsigned char> CsDxil;
			std::string RootLayoutKey;
		};

		struct ComputeKeyView
		{
			DxilView Cs;
			std::string_view RootLayout;
		};

		ComputeKeyView MakeComputeView(const ComputeCacheKey &k)
		{
			return ComputeKeyView{ MakeDxilView(k.CsDxil), std::string_view(k.RootLayoutKey) };
		}

		struct ComputeKeyLess
		{
			using is_transparent = std::true_type;

			template <typename A, typename B>
			bool operator()(const A &a, const B &b) const
			{
				const ComputeKeyView va = Convert(a);
				const ComputeKeyView vb = Convert(b);
				const int cmp = CompareBytes(va.Cs, vb.Cs);
				if (cmp != 0) return cmp < 0;
				return va.RootLayout < vb.RootLayout;
			}

			static ComputeKeyView Convert(const ComputeCacheKey &k) { return MakeComputeView(k); }
			static ComputeKeyView Convert(const ComputeKeyView &v) { return v; }
		};
	}

	D3D12PsoStateKey::D3D12PsoStateKey()
		: RtvFormats(), BlendEnabled(), ColorWriteMasks()
	{
		RtvFormats.fill(DXGI_FORMAT_UNKNOWN);
		BlendEnabled.fill(true);
		ColorWriteMasks.fill(D3D12_COLOR_WRITE_ENABLE_ALL);
	}

	D3D12PsoStateKey::D3D12PsoStateKey(const RHIGraphicsPipelineDesc &desc)
		: D3D12PsoStateKey()
	{
		SetFromDesc(desc);
	}

	void D3D12PsoStateKey::SetFromDesc(const RHIGraphicsPipelineDesc &desc)
	{
		Blend = desc.Blend;
		BlendEnabled.fill(true);
		ColorWrite = desc.ColorWrite;
		ColorWriteMasks.fill(D3D12_COLOR_WRITE_ENABLE_ALL);
		DepthFunc = desc.DepthFunc;
		DepthTest = desc.DepthTest;
		DepthWrite = desc.DepthWrite;
		Cull = desc.Cull;
		Primitive = desc.Primitive;
		Fill = desc.Fill;
	}

	void D3D12PsoStateKey::SetColorTargets(std::initializer_list<DXGI_FORMAT> formats)
	{
		RtvFormats.fill(DXGI_FORMAT_UNKNOWN);
		NumRenderTargets = static_cast<uint32_t>(std::min(formats.size(),
			static_cast<size_t>(kMaxColorAttachments)));
		uint32_t i = 0;
		for (DXGI_FORMAT format : formats)
		{
			if (i >= NumRenderTargets) break;
			RtvFormats[i++] = format;
		}
	}

	void D3D12PsoStateKey::SetColorTargets(const std::vector<DXGI_FORMAT> &formats)
	{
		RtvFormats.fill(DXGI_FORMAT_UNKNOWN);
		NumRenderTargets = static_cast<uint32_t>(std::min(formats.size(),
			static_cast<size_t>(kMaxColorAttachments)));
		for (uint32_t i = 0; i < NumRenderTargets; ++i)
			RtvFormats[i] = formats[i];
	}

	void D3D12PsoStateKey::SetBlendMode(BlendMode mode)
	{
		Blend = mode;
		BlendEnabled.fill(true);
	}

	void D3D12PsoStateKey::SetDepthState(CompareMode func, bool test, bool write)
	{
		DepthFunc = func;
		DepthTest = test;
		DepthWrite = write;
	}

	void D3D12PsoStateKey::SetColorWrite(bool enabled)
	{
		ColorWrite = enabled;
		ColorWriteMasks.fill(enabled ? D3D12_COLOR_WRITE_ENABLE_ALL : 0);
	}

	void D3D12PsoStateKey::SetDepthBias(float factor, float units)
	{
		if (!std::isfinite(factor)) factor = 0.0f;
		if (!std::isfinite(units)) units = 0.0f;
		const double bounded = std::max(static_cast<double>(std::numeric_limits<int32_t>::min()),
			std::min(static_cast<double>(std::numeric_limits<int32_t>::max()), static_cast<double>(units)));
		DepthBias = static_cast<int32_t>(std::lround(bounded));
		SlopeScaledDepthBias = factor;
	}

	bool D3D12PsoStateKey::operator<(const D3D12PsoStateKey &o) const
	{
		const auto a = std::tie(Offscreen, NumRenderTargets, RtvFormats, DsvFormat, SampleCount,
			SampleQuality, Blend, BlendEnabled, ColorWrite, ColorWriteMasks, DepthFunc, DepthTest,
			DepthWrite, Cull, Primitive, Fill, DepthBias, SlopeScaledDepthBias, DepthBiasClamp,
			OverrideVertexAttributes);
		const auto b = std::tie(o.Offscreen, o.NumRenderTargets, o.RtvFormats, o.DsvFormat,
			o.SampleCount, o.SampleQuality, o.Blend, o.BlendEnabled, o.ColorWrite, o.ColorWriteMasks,
			o.DepthFunc, o.DepthTest, o.DepthWrite, o.Cull, o.Primitive, o.Fill, o.DepthBias,
			o.SlopeScaledDepthBias, o.DepthBiasClamp, o.OverrideVertexAttributes);
		if (a != b) return a < b;
		return LessAttributes(VertexAttributes, o.VertexAttributes);
	}

	std::vector<D3D12_INPUT_ELEMENT_DESC> MakeD3D12InputElementDescs(
		const std::vector<D3D12ResolvedInputElement> &elements)
	{
		std::vector<D3D12_INPUT_ELEMENT_DESC> out(elements.size());
		for (size_t i = 0; i < elements.size(); ++i)
		{
			const auto &src = elements[i];
			auto &dst = out[i];
			dst.SemanticName = src.SemanticName.c_str();
			dst.SemanticIndex = src.SemanticIndex;
			dst.Format = src.Format;
			dst.InputSlot = src.InputSlot;
			dst.AlignedByteOffset = src.AlignedByteOffset;
			dst.InputSlotClass = src.InputSlotClass;
			dst.InstanceDataStepRate = src.InstanceDataStepRate;
		}
		return out;
	}

	bool BuildD3D12ResolvedInputs(const D3D12ShaderModuleRef &module,
		const std::vector<RHIVertexAttribute> &attributes,
		std::vector<D3D12ResolvedInputElement> &outElements,
		std::vector<D3D12InputSlotInfo> *outSlots, std::string &error)
	{
		outElements.clear();
		if (outSlots) outSlots->clear();
		error.clear();
		if (!module)
		{
			error = "null shader module for input layout";
			return false;
		}

		const auto &semantics = module->GetSidecar().vertexSemantics;
		outElements.reserve(attributes.size());
		for (size_t i = 0; i < attributes.size(); ++i)
		{
			const RHIVertexAttribute &attr = attributes[i];
			if (attr.Stream >= D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT)
			{
				error = module->GetName() + ": vertex attribute '" + attr.Name
					+ "' stream exceeds D3D12 input slot limit";
				return false;
			}

			int location = attr.Location >= 0 ? attr.Location
				: module->ResolveAttribLocation(attr.Name);
			const D3D12SidecarSemantic *sem = nullptr;
			if (location >= 0)
			{
				for (const auto &s : semantics)
				{
					if (IsUserVertexSemantic(s) && static_cast<int64_t>(s.index) == location)
					{
						sem = &s;
						break;
					}
				}
			}
			else
			{
				size_t ordinal = 0;
				for (const auto &s : semantics)
				{
					if (!IsUserVertexSemantic(s)) continue;
					if (ordinal == i)
					{
						sem = &s;
						break;
					}
					++ordinal;
				}
			}

			D3D12ResolvedInputElement elem;
			if (sem != nullptr)
			{
				elem.SemanticName = sem->name;
				elem.SemanticIndex = sem->index;
			}
			else
			{
				elem.SemanticName = "TEXCOORD";
				elem.SemanticIndex = location >= 0 ? static_cast<uint32_t>(location)
					: static_cast<uint32_t>(i);
			}
			elem.Format = D3D12EnumMap::VertexFormat(attr.Format);
			elem.InputSlot = attr.Stream;
			elem.AlignedByteOffset = attr.Offset;
			elem.InputSlotClass = attr.Divisor > 0
				? D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA
				: D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
			elem.InstanceDataStepRate = attr.Divisor > 0 ? attr.Divisor : 0;
			elem.Stride = attr.Stride;
			elem.ConstantFill = attr.ConstantFill;

			for (const auto &existing : outElements)
			{
				if (existing.SemanticName == elem.SemanticName
					&& existing.SemanticIndex == elem.SemanticIndex)
				{
					error = module->GetName() + ": duplicate input semantic "
						+ elem.SemanticName + std::to_string(elem.SemanticIndex);
					return false;
				}
			}

			outElements.push_back(elem);
			if (outSlots)
			{
				bool found = false;
				for (const auto &slot : *outSlots)
					if (slot.InputSlot == elem.InputSlot) { found = true; break; }
				if (!found)
				{
					D3D12InputSlotInfo slot;
					slot.InputSlot = elem.InputSlot;
					slot.Stride = elem.Stride;
					slot.InstanceDataStepRate = elem.InstanceDataStepRate;
					slot.PerInstance = elem.InputSlotClass == D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
					slot.ConstantFill = elem.ConstantFill;
					outSlots->push_back(slot);
				}
			}
		}
		return true;
	}

	struct D3D12PipelineCache::Impl
	{
		struct GraphicsEntry
		{
			D3D12ShaderModuleRef Module;
			ComPtr<ID3D12PipelineState> Pso;
		};

		struct GraphicsFastEntry
		{
			D3D12ShaderModuleRef Module;
			uint64_t ContentVersion = 0;
			std::vector<RHIVertexAttribute> DescVertexAttributes;
			D3D12PsoStateKey State;
			ComPtr<ID3D12PipelineState> Pso;
		};

		struct ComputeEntry
		{
			D3D12ShaderModuleRef Module;
			ComPtr<ID3D12PipelineState> Pso;
		};

		bool Fail(const std::string &message, std::string *error)
		{
			LastError = message;
			if (error) *error = message;
			FURYE << message;
			return false;
		}

		mutable std::mutex Mutex;
		ID3D12Device *Device = nullptr;
		std::string LastError;
		std::map<GraphicsCacheKey, GraphicsEntry, GraphicsKeyLess> Graphics;
		GraphicsFastEntry FastGraphics;
		std::map<ComputeCacheKey, ComputeEntry, ComputeKeyLess> Compute;
		uint64_t GraphicsHits = 0;
		uint64_t GraphicsCreates = 0;
		uint64_t GraphicsCreateMicroseconds = 0;
		uint64_t ComputeHits = 0;
		uint64_t ComputeCreates = 0;
		uint64_t ComputeCreateMicroseconds = 0;
	};

	D3D12PipelineCache::D3D12PipelineCache()
		: m_Impl(std::make_unique<Impl>())
	{
	}

	D3D12PipelineCache::D3D12PipelineCache(ID3D12Device *device)
		: D3D12PipelineCache()
	{
		m_Impl->Device = device;
	}

	D3D12PipelineCache::D3D12PipelineCache(RHID3D12Device *device)
		: D3D12PipelineCache(device ? device->GetNativeDevice() : nullptr)
	{
	}

	D3D12PipelineCache::~D3D12PipelineCache()
	{
		if (!D3D12Stats::Enabled()) return;
		std::cerr << "D3D12 stats graphics PSO hits=" << m_Impl->GraphicsHits
			<< " creates=" << m_Impl->GraphicsCreates << " createUs=" << m_Impl->GraphicsCreateMicroseconds
			<< " cached=" << m_Impl->Graphics.size() << std::endl;
		std::cerr << "D3D12 stats compute PSO hits=" << m_Impl->ComputeHits
			<< " creates=" << m_Impl->ComputeCreates << " createUs=" << m_Impl->ComputeCreateMicroseconds
			<< " cached=" << m_Impl->Compute.size() << std::endl;
	}

	bool D3D12PipelineCache::SetDevice(ID3D12Device *device)
	{
		if (!device) return false;
		std::lock_guard<std::mutex> lock(m_Impl->Mutex);
		if (m_Impl->Device == nullptr)
		{
			m_Impl->Device = device;
			return true;
		}
		return m_Impl->Device == device;
	}

	bool D3D12PipelineCache::SetDevice(RHID3D12Device *device)
	{
		return SetDevice(device ? device->GetNativeDevice() : nullptr);
	}

	ID3D12Device *D3D12PipelineCache::GetDevice() const
	{
		std::lock_guard<std::mutex> lock(m_Impl->Mutex);
		return m_Impl->Device;
	}

	Microsoft::WRL::ComPtr<ID3D12PipelineState> D3D12PipelineCache::GetOrCreateGraphics(
		const D3D12ShaderModuleRef &module, const RHIGraphicsPipelineDesc &desc,
		const D3D12PsoStateKey &stateKey, std::string *error)
	{
		std::lock_guard<std::mutex> lock(m_Impl->Mutex);
		auto fail = [&](const std::string &reason) -> ComPtr<ID3D12PipelineState>
		{
			m_Impl->Fail(reason, error);
			return nullptr;
		};

		if (!module || !module->IsValid())
			return fail("D3D12GraphicsPSO: null or invalid shader module");
		if (module->IsCompute())
			return fail("D3D12GraphicsPSO " + module->GetName() + ": module is compute");
		if (!module->GetRootSignature())
			return fail("D3D12GraphicsPSO " + module->GetName() + ": missing root signature");
		ID3D12Device *device = m_Impl->Device;
		if (!device)
			return fail("D3D12GraphicsPSO " + module->GetName() + ": no ID3D12Device set on cache");

		auto &fast = m_Impl->FastGraphics;
		if (fast.Pso && fast.Module == module && fast.ContentVersion == module->GetContentVersion()
			&& fast.State == stateKey && EqualAttributes(fast.DescVertexAttributes, desc.VertexAttributes))
		{
			++m_Impl->GraphicsHits;
			if (error) error->clear();
			m_Impl->LastError.clear();
			return fast.Pso;
		}
		auto remember = [&](const ComPtr<ID3D12PipelineState> &pso) {
			fast.Module = module;
			fast.ContentVersion = module->GetContentVersion();
			fast.DescVertexAttributes = desc.VertexAttributes;
			fast.State = stateKey;
			fast.Pso = pso;
		};

		D3D12PsoStateKey state = stateKey;
		if (state.NumRenderTargets > kMaxColorAttachments)
			return fail("D3D12GraphicsPSO " + module->GetName() + ": NumRenderTargets exceeds 8");
		state.SampleCount = std::max(1u, state.SampleCount);
		for (uint32_t i = 0; i < kMaxColorAttachments; ++i)
		{
			if (i >= state.NumRenderTargets)
			{
				state.RtvFormats[i] = DXGI_FORMAT_UNKNOWN;
				state.BlendEnabled[i] = true;
				state.ColorWriteMasks[i] = D3D12_COLOR_WRITE_ENABLE_ALL;
				continue;
			}
			if (state.RtvFormats[i] == DXGI_FORMAT_UNKNOWN)
				return fail("D3D12GraphicsPSO " + module->GetName()
					+ ": missing RTV format for color slot " + std::to_string(i));
		}

		const std::vector<RHIVertexAttribute> &layout = stateKey.OverrideVertexAttributes
			? stateKey.VertexAttributes : desc.VertexAttributes;
		std::vector<D3D12ResolvedInputElement> inputs;
		std::string inputError;
		if (!BuildD3D12ResolvedInputs(module, layout, inputs, nullptr, inputError))
			return fail("D3D12GraphicsPSO input layout: " + inputError);

		// Clear layout fields after resolving; resolved Inputs carry the identity.
		state.VertexAttributes.clear();
		state.OverrideVertexAttributes = false;

		D3D12_SHADER_BYTECODE vs = module->GetVertexBytecode(state.Offscreen);
		if (vs.pShaderBytecode == nullptr || vs.BytecodeLength == 0)
			return fail("D3D12GraphicsPSO " + module->GetName()
				+ (state.Offscreen ? ": offscreen vertex DXIL is missing"
					: ": vertex DXIL is empty"));

		const std::string rootLayoutKey = module->GetRootLayoutCacheKey();
		const auto &vsDxil = module->GetVertexDxil(state.Offscreen);
		const auto &psDxil = module->GetFragmentDxil();

		GraphicsKeyView view{ MakeDxilView(vsDxil), MakeDxilView(psDxil),
			std::string_view(rootLayoutKey), &inputs, &state };
		auto found = m_Impl->Graphics.find(view);
		if (found != m_Impl->Graphics.end())
		{
			++m_Impl->GraphicsHits;
			if (error) error->clear();
			m_Impl->LastError.clear();
			remember(found->second.Pso);
			return found->second.Pso;
		}

		D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
		psoDesc.pRootSignature = module->GetRootSignature();
		psoDesc.VS = vs;
		psoDesc.PS = module->GetFragmentBytecode();

		D3D12_BLEND_DESC &blend = psoDesc.BlendState;
		blend.AlphaToCoverageEnable = FALSE;
		blend.IndependentBlendEnable = TRUE;
		for (uint32_t i = 0; i < kMaxColorAttachments; ++i)
		{
			auto &rt = blend.RenderTarget[i];
			rt.BlendEnable = D3D12EnumMap::BlendEnabled(state.Blend) && state.BlendEnabled[i];
			rt.LogicOpEnable = FALSE;
			rt.SrcBlend = D3D12EnumMap::BlendModeSrc(state.Blend);
			rt.DestBlend = D3D12EnumMap::BlendModeDest(state.Blend);
			rt.BlendOp = D3D12EnumMap::BlendModeOp(state.Blend);
			rt.SrcBlendAlpha = D3D12EnumMap::BlendModeSrc(state.Blend);
			rt.DestBlendAlpha = D3D12EnumMap::BlendModeDest(state.Blend);
			rt.BlendOpAlpha = D3D12EnumMap::BlendModeOp(state.Blend);
			rt.RenderTargetWriteMask = state.ColorWrite
				? static_cast<UINT8>(state.ColorWriteMasks[i] & D3D12_COLOR_WRITE_ENABLE_ALL)
				: 0;
		}
		psoDesc.SampleMask = D3D12_DEFAULT_SAMPLE_MASK;

		D3D12_RASTERIZER_DESC &raster = psoDesc.RasterizerState;
		raster.FillMode = D3D12EnumMap::Fill(state.Fill);
		raster.CullMode = D3D12EnumMap::Cull(state.Cull);
		raster.FrontCounterClockwise = state.Offscreen ? FALSE : TRUE;
		raster.DepthBias = state.DepthBias;
		raster.DepthBiasClamp = state.DepthBiasClamp;
		raster.SlopeScaledDepthBias = state.SlopeScaledDepthBias;
		raster.DepthClipEnable = TRUE;
		raster.MultisampleEnable = state.SampleCount > 1 ? TRUE : FALSE;
		raster.AntialiasedLineEnable = FALSE;
		raster.ForcedSampleCount = 0;
		raster.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

		D3D12_DEPTH_STENCIL_DESC &depth = psoDesc.DepthStencilState;
		const bool hasDsv = state.DsvFormat != DXGI_FORMAT_UNKNOWN;
		depth.DepthEnable = state.DepthTest && hasDsv;
		depth.DepthWriteMask = (state.DepthTest && state.DepthWrite && hasDsv)
			? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
		depth.DepthFunc = state.DepthTest ? D3D12EnumMap::Compare(state.DepthFunc)
			: D3D12_COMPARISON_FUNC_ALWAYS;
		depth.StencilEnable = FALSE;
		depth.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
		depth.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
		for (D3D12_DEPTH_STENCILOP_DESC *face : { &depth.FrontFace, &depth.BackFace })
		{
			face->StencilFailOp = D3D12_STENCIL_OP_KEEP;
			face->StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
			face->StencilPassOp = D3D12_STENCIL_OP_KEEP;
			face->StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS;
		}

		std::vector<D3D12_INPUT_ELEMENT_DESC> inputDescs = MakeD3D12InputElementDescs(inputs);
		psoDesc.InputLayout.NumElements = static_cast<UINT>(inputDescs.size());
		psoDesc.InputLayout.pInputElementDescs = inputDescs.empty() ? nullptr : inputDescs.data();
		psoDesc.PrimitiveTopologyType = D3D12EnumMap::PrimitiveType(state.Primitive);
		psoDesc.SampleDesc.Count = state.SampleCount;
		psoDesc.SampleDesc.Quality = state.SampleQuality;
		psoDesc.NodeMask = 0;
		psoDesc.CachedPSO.pCachedBlob = nullptr;
		psoDesc.CachedPSO.CachedBlobSizeInBytes = 0;
		psoDesc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;

		psoDesc.NumRenderTargets = state.NumRenderTargets;
		for (uint32_t i = 0; i < kMaxColorAttachments; ++i)
			psoDesc.RTVFormats[i] = state.RtvFormats[i];
		psoDesc.DSVFormat = state.DsvFormat;

		ComPtr<ID3D12PipelineState> pso;
		const auto start = D3D12Stats::Now();
		const HRESULT hr = device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pso));
		if (FAILED(hr) || !pso)
			return fail("D3D12GraphicsPSO " + module->GetName()
				+ (state.Offscreen ? " (offscreen)" : " (normal)")
				+ " CreateGraphicsPipelineState failed hr=" + FormatHresult(hr));
		++m_Impl->GraphicsCreates;
		m_Impl->GraphicsCreateMicroseconds += D3D12Stats::Microseconds(start);

		const std::string debugName = module->GetName() + (state.Offscreen ? " [offscreen]" : " [normal]");
		pso->SetName(Widen(debugName).c_str());

		GraphicsCacheKey owned{ vsDxil, psDxil, rootLayoutKey, inputs, state };
		Impl::GraphicsEntry entry{ module, pso };
		m_Impl->Graphics.emplace(std::move(owned), std::move(entry));
		if (error) error->clear();
		m_Impl->LastError.clear();
		remember(pso);
		return pso;
	}

	Microsoft::WRL::ComPtr<ID3D12PipelineState> D3D12PipelineCache::GetOrCreateCompute(
		const D3D12ShaderModuleRef &module, std::string *error)
	{
		std::lock_guard<std::mutex> lock(m_Impl->Mutex);
		auto fail = [&](const std::string &reason) -> ComPtr<ID3D12PipelineState>
		{
			m_Impl->Fail(reason, error);
			return nullptr;
		};

		if (!module || !module->IsValid())
			return fail("D3D12ComputePSO: null or invalid shader module");
		if (!module->IsCompute())
			return fail("D3D12ComputePSO " + module->GetName() + ": module is not compute");
		if (!module->GetRootSignature())
			return fail("D3D12ComputePSO " + module->GetName() + ": missing root signature");
		ID3D12Device *device = m_Impl->Device;
		if (!device)
			return fail("D3D12ComputePSO " + module->GetName() + ": no ID3D12Device set on cache");

		D3D12_SHADER_BYTECODE cs = module->GetComputeBytecode();
		if (cs.pShaderBytecode == nullptr || cs.BytecodeLength == 0)
			return fail("D3D12ComputePSO " + module->GetName() + ": compute DXIL is empty");

		const std::string rootLayoutKey = module->GetRootLayoutCacheKey();
		ComputeKeyView view{ MakeDxilView(module->GetComputeDxil()), std::string_view(rootLayoutKey) };
		auto found = m_Impl->Compute.find(view);
		if (found != m_Impl->Compute.end())
		{
			++m_Impl->ComputeHits;
			if (error) error->clear();
			m_Impl->LastError.clear();
			return found->second.Pso;
		}

		D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc = {};
		psoDesc.pRootSignature = module->GetRootSignature();
		psoDesc.CS = cs;
		psoDesc.NodeMask = 0;
		psoDesc.CachedPSO.pCachedBlob = nullptr;
		psoDesc.CachedPSO.CachedBlobSizeInBytes = 0;
		psoDesc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;

		ComPtr<ID3D12PipelineState> pso;
		const auto start = D3D12Stats::Now();
		const HRESULT hr = device->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&pso));
		if (FAILED(hr) || !pso)
			return fail("D3D12ComputePSO " + module->GetName()
				+ " CreateComputePipelineState failed hr=" + FormatHresult(hr));
		++m_Impl->ComputeCreates;
		m_Impl->ComputeCreateMicroseconds += D3D12Stats::Microseconds(start);

		pso->SetName(Widen(module->GetName() + " [compute]").c_str());

		ComputeCacheKey owned{ module->GetComputeDxil(), rootLayoutKey };
		Impl::ComputeEntry entry{ module, pso };
		m_Impl->Compute.emplace(std::move(owned), std::move(entry));
		if (error) error->clear();
		m_Impl->LastError.clear();
		return pso;
	}

	size_t D3D12PipelineCache::GetCachedGraphicsCount() const
	{
		std::lock_guard<std::mutex> lock(m_Impl->Mutex);
		return m_Impl->Graphics.size();
	}

	size_t D3D12PipelineCache::GetCachedComputeCount() const
	{
		std::lock_guard<std::mutex> lock(m_Impl->Mutex);
		return m_Impl->Compute.size();
	}

	std::string D3D12PipelineCache::GetLastError() const
	{
		std::lock_guard<std::mutex> lock(m_Impl->Mutex);
		return m_Impl->LastError;
	}

	void D3D12PipelineCache::Clear()
	{
		std::lock_guard<std::mutex> lock(m_Impl->Mutex);
		m_Impl->Graphics.clear();
		m_Impl->FastGraphics = {};
		m_Impl->Compute.clear();
	}

	D3D12GraphicsPipeline::D3D12GraphicsPipeline(const RHIGraphicsPipelineDesc &desc,
		const D3D12ShaderModuleRef &shaders)
		: m_Desc(desc), m_Shaders(shaders)
	{
	}

	D3D12GraphicsPipeline::D3D12GraphicsPipeline(const RHIGraphicsPipelineDesc &desc,
		const D3D12ShaderModuleRef &shaders, ID3D12Device *device)
		: m_Desc(desc), m_Shaders(shaders), m_OwnCache(device)
	{
	}

	ID3D12PipelineState *D3D12GraphicsPipeline::GetNativePso(const D3D12PsoStateKey &state,
		ID3D12Device *device, std::string *error)
	{
		if (device && !m_OwnCache.SetDevice(device))
		{
			const std::string msg = "D3D12GraphicsPipeline " + m_Desc.Name + ": device mismatch";
			if (error) *error = msg;
			FURYE << msg;
			return nullptr;
		}
		ComPtr<ID3D12PipelineState> pso = m_OwnCache.GetOrCreateGraphics(m_Shaders, m_Desc, state, error);
		return pso.Get();
	}

	ID3D12PipelineState *D3D12GraphicsPipeline::GetNormalPso(const D3D12PsoStateKey &state,
		ID3D12Device *device, std::string *error)
	{
		D3D12PsoStateKey s = state;
		s.Offscreen = false;
		return GetNativePso(s, device, error);
	}

	ID3D12PipelineState *D3D12GraphicsPipeline::GetOffscreenPso(const D3D12PsoStateKey &state,
		ID3D12Device *device, std::string *error)
	{
		D3D12PsoStateKey s = state;
		s.Offscreen = true;
		return GetNativePso(s, device, error);
	}

	ID3D12PipelineState *D3D12GraphicsPipeline::GetNativePso(D3D12PipelineCache &cache,
		const D3D12PsoStateKey &state, std::string *error) const
	{
		ComPtr<ID3D12PipelineState> pso = cache.GetOrCreateGraphics(m_Shaders, m_Desc, state, error);
		return pso.Get();
	}

	D3D_PRIMITIVE_TOPOLOGY D3D12GraphicsPipeline::NativeTopology(RHIPrimitiveMode mode)
	{
		return D3D12EnumMap::Primitive(mode);
	}

	D3D12ComputePipeline::D3D12ComputePipeline(const D3D12ShaderModuleRef &module)
		: m_Module(module)
	{
	}

	D3D12ComputePipeline::D3D12ComputePipeline(const D3D12ShaderModuleRef &module, ID3D12Device *device)
		: m_Module(module), m_OwnCache(device)
	{
	}

	ID3D12PipelineState *D3D12ComputePipeline::GetNativePso(ID3D12Device *device, std::string *error)
	{
		if (device && !m_OwnCache.SetDevice(device))
		{
			const std::string msg = "D3D12ComputePipeline: device mismatch";
			if (error) *error = msg;
			FURYE << msg;
			return nullptr;
		}
		ComPtr<ID3D12PipelineState> pso = m_OwnCache.GetOrCreateCompute(m_Module, error);
		return pso.Get();
	}

	ID3D12PipelineState *D3D12ComputePipeline::GetNativePso(D3D12PipelineCache &cache,
		std::string *error) const
	{
		ComPtr<ID3D12PipelineState> pso = cache.GetOrCreateCompute(m_Module, error);
		return pso.Get();
	}
}

#endif // FURY_RHI_D3D12
