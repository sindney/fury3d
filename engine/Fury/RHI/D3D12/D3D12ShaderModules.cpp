#include "Fury/RHI/D3D12/D3D12ShaderModules.h"

#if FURY_RHI_D3D12

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

#include "Fury/Log.h"
#include "Fury/RHI/D3D12/D3D12Stats.h"

namespace fury
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		constexpr size_t kDxilHeaderBytes = 32;
		constexpr uint32_t kMaxPartCount = 1024;

		uint32_t FourCC(char a, char b, char c, char d)
		{
			return static_cast<uint32_t>(static_cast<uint8_t>(a)) |
				(static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8) |
				(static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16) |
				(static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
		}

		uint32_t ReadU32(const unsigned char *p)
		{
			uint32_t v = 0;
			std::memcpy(&v, p, sizeof(v));
			return v;
		}

		uint16_t ReadU16(const unsigned char *p)
		{
			uint16_t v = 0;
			std::memcpy(&v, p, sizeof(v));
			return v;
		}

		bool IsValidSignedDxilContainer(const std::vector<unsigned char> &data, std::string &error)
		{
			if (data.size() < kDxilHeaderBytes || data.size() > 0x80000000ULL)
			{
				error = "DXIL container size invalid";
				return false;
			}
			const unsigned char *p = data.data();
			if (ReadU32(p) != FourCC('D', 'X', 'B', 'C') || ReadU16(p + 20) != 1 || ReadU16(p + 22) != 0 ||
				ReadU32(p + 24) != data.size())
			{
				error = "DXIL container header invalid";
				return false;
			}
			const uint32_t partCount = ReadU32(p + 28);
			const uint64_t tableBytes = kDxilHeaderBytes + static_cast<uint64_t>(partCount) * 4;
			if (partCount == 0 || partCount > kMaxPartCount || tableBytes > data.size())
			{
				error = "DXIL part table invalid";
				return false;
			}
			bool hasDxil = false;
			for (uint32_t i = 0; i < partCount; ++i)
			{
				const uint32_t off = ReadU32(p + kDxilHeaderBytes + i * 4);
				if (off < tableBytes || static_cast<uint64_t>(off) + 8 > data.size())
				{
					error = "DXIL part offset out of bounds";
					return false;
				}
				const uint32_t partSize = ReadU32(p + off + 4);
				if (static_cast<uint64_t>(off) + 8 + partSize > data.size())
				{
					error = "DXIL part body out of bounds";
					return false;
				}
				if (ReadU32(p + off) == FourCC('D', 'X', 'I', 'L') && partSize > 0)
					hasDxil = true;
			}
			if (!hasDxil)
			{
				error = "DXIL container has no DXIL part";
				return false;
			}
			bool allZero = true, allBypass = true;
			for (int i = 0; i < 16; ++i)
			{
				if (p[4 + i] != 0x00) allZero = false;
				if (p[4 + i] != 0x02) allBypass = false;
			}
			if (allZero || allBypass)
			{
				error = "DXIL container lacks retail signature";
				return false;
			}
			return true;
		}

		uint32_t RangeTypeForNamespace(char ns)
		{
			switch (ns)
			{
			case 'b': return D3D12_SIDECAR_RANGE_CBV;
			case 't': return D3D12_SIDECAR_RANGE_SRV;
			case 'u': return D3D12_SIDECAR_RANGE_UAV;
			case 's': return D3D12_SIDECAR_RANGE_SAMPLER;
			default: return (std::numeric_limits<uint32_t>::max)();
			}
		}

		D3D12_ROOT_PARAMETER_TYPE NativeRootParameterType(uint32_t type)
		{
			switch (type)
			{
			case D3D12_SIDECAR_ROOT_PARAM_TABLE: return D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			case D3D12_SIDECAR_ROOT_PARAM_CONSTANTS: return D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
			case D3D12_SIDECAR_ROOT_PARAM_CBV: return D3D12_ROOT_PARAMETER_TYPE_CBV;
			default: return D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			}
		}

		D3D12_DESCRIPTOR_RANGE_TYPE NativeDescriptorRangeType(uint32_t type)
		{
			switch (type)
			{
			case D3D12_SIDECAR_RANGE_SRV: return D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
			case D3D12_SIDECAR_RANGE_UAV: return D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
			case D3D12_SIDECAR_RANGE_CBV: return D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
			case D3D12_SIDECAR_RANGE_SAMPLER: return D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
			default: return D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
			}
		}

		std::string FormatHr(HRESULT hr)
		{
			char buf[16];
			std::snprintf(buf, sizeof(buf), "0x%08x", static_cast<unsigned int>(hr));
			return std::string(buf);
		}

		D3D12_SHADER_BYTECODE MakeBytecode(const std::vector<unsigned char> &data)
		{
			D3D12_SHADER_BYTECODE bc = {};
			bc.pShaderBytecode = data.empty() ? nullptr : data.data();
			bc.BytecodeLength = data.size();
			return bc;
		}
	}

	std::string MakeD3D12RootLayoutCacheKey(const D3D12RootLayout &layout)
	{
		std::string key = "f=" + std::to_string(layout.rootSignatureFlags);
		for (const auto &p : layout.parameters)
		{
			key += "|p:" + std::to_string(p.type) + "," + std::to_string(p.shaderVisibility) + "," +
				std::to_string(p.shaderRegister) + "," + std::to_string(p.registerSpace) + "," +
				std::to_string(p.num32BitValues);
			for (const auto &r : p.ranges)
			{
				key += ";r:" + std::to_string(r.rangeType) + "," + std::to_string(r.numDescriptors) + "," +
					std::to_string(r.baseShaderRegister) + "," + std::to_string(r.registerSpace) + "," +
					std::to_string(r.offsetInDescriptorsFromTableStart);
			}
		}
		return key;
	}

	ComPtr<ID3D12RootSignature> CreateD3D12NativeRootSignature(
		ID3D12Device *device, const D3D12RootLayout &layout, std::string &error)
	{
		ComPtr<ID3D12RootSignature> rootSignature;
		error.clear();
		if (!device)
		{
			error = "null ID3D12Device for root signature creation";
			return nullptr;
		}

		std::vector<std::vector<D3D12_DESCRIPTOR_RANGE>> paramRanges(layout.parameters.size());
		std::vector<D3D12_ROOT_PARAMETER> params(layout.parameters.size());
		for (size_t i = 0; i < layout.parameters.size(); ++i)
		{
			const D3D12RootLayoutParameter &src = layout.parameters[i];
			D3D12_ROOT_PARAMETER &rp = params[i];
			rp = {};
			rp.ParameterType = NativeRootParameterType(src.type);
			rp.ShaderVisibility = static_cast<D3D12_SHADER_VISIBILITY>(src.shaderVisibility);
			if (src.type == D3D12_SIDECAR_ROOT_PARAM_TABLE)
			{
				auto &ranges = paramRanges[i];
				ranges.reserve(src.ranges.size());
				for (const auto &r : src.ranges)
				{
					D3D12_DESCRIPTOR_RANGE dr = {};
					dr.RangeType = NativeDescriptorRangeType(r.rangeType);
					dr.NumDescriptors = r.numDescriptors;
					dr.BaseShaderRegister = r.baseShaderRegister;
					dr.RegisterSpace = r.registerSpace;
					dr.OffsetInDescriptorsFromTableStart = r.offsetInDescriptorsFromTableStart;
					ranges.push_back(dr);
				}
				rp.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(ranges.size());
				rp.DescriptorTable.pDescriptorRanges = ranges.empty() ? nullptr : ranges.data();
			}
			else if (src.type == D3D12_SIDECAR_ROOT_PARAM_CONSTANTS)
			{
				rp.Constants.ShaderRegister = src.shaderRegister;
				rp.Constants.RegisterSpace = src.registerSpace;
				rp.Constants.Num32BitValues = src.num32BitValues;
			}
			else
			{
				rp.Descriptor.ShaderRegister = src.shaderRegister;
				rp.Descriptor.RegisterSpace = src.registerSpace;
			}
		}

		D3D12_ROOT_SIGNATURE_DESC desc = {};
		desc.NumParameters = static_cast<UINT>(params.size());
		desc.pParameters = params.empty() ? nullptr : params.data();
		desc.NumStaticSamplers = 0;
		desc.pStaticSamplers = nullptr;
		desc.Flags = static_cast<D3D12_ROOT_SIGNATURE_FLAGS>(layout.rootSignatureFlags);

		ComPtr<ID3DBlob> blob, errors;
		HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1_0,
			&blob, &errors);
		if (FAILED(hr) || !blob)
		{
			error = "D3D12SerializeRootSignature failed hr=" + FormatHr(hr);
			if (errors && errors->GetBufferPointer())
				error += " " + std::string(static_cast<const char *>(errors->GetBufferPointer()),
					errors->GetBufferSize());
			return nullptr;
		}
		hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
			IID_PPV_ARGS(&rootSignature));
		if (FAILED(hr) || !rootSignature)
		{
			error = "CreateRootSignature failed hr=" + FormatHr(hr);
			return nullptr;
		}
		return rootSignature;
	}

	ComPtr<ID3D12RootSignature> D3D12RootSignatureCache::GetOrCreate(ID3D12Device *device,
		const D3D12RootLayout &layout, std::string &error)
	{
		if (!device)
		{
			error = "null ID3D12Device for root signature cache";
			return nullptr;
		}
		const std::string key = MakeD3D12RootLayoutCacheKey(layout);
		std::lock_guard<std::mutex> lock(m_Mutex);
		auto it = m_Cache.find({ device, key });
		if (it != m_Cache.end())
		{
			++m_HitCount;
			return it->second;
		}
		const auto start = D3D12Stats::Now();
		ComPtr<ID3D12RootSignature> created = CreateD3D12NativeRootSignature(device, layout, error);
		if (created)
		{
			++m_CreateCount;
			m_CreateMicroseconds += D3D12Stats::Microseconds(start);
			m_Cache.emplace(std::make_pair(device, key), created);
		}
		return created;
	}

	size_t D3D12RootSignatureCache::GetCachedCount() const
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		return m_Cache.size();
	}

	void D3D12RootSignatureCache::LogStats() const
	{
		if (!D3D12Stats::Enabled()) return;
		std::lock_guard<std::mutex> lock(m_Mutex);
		std::cerr << "D3D12 stats root cache hits=" << m_HitCount << " creates=" << m_CreateCount
			<< " createUs=" << m_CreateMicroseconds << " cached=" << m_Cache.size() << std::endl;
	}

	void D3D12RootSignatureCache::Clear()
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_Cache.clear();
	}

	std::shared_ptr<D3D12RootSignatureCache> D3D12RootSignatureCache::DefaultCache()
	{
		static std::mutex mutex;
		static std::weak_ptr<D3D12RootSignatureCache> weak;
		std::lock_guard<std::mutex> lock(mutex);
		auto shared = weak.lock();
		if (!shared)
		{
			shared = std::make_shared<D3D12RootSignatureCache>();
			weak = shared;
		}
		return shared;
	}

	std::shared_ptr<D3D12ShaderModule> D3D12ShaderModule::Create(ID3D12Device *device,
		const std::string &name, const RHIShaderBlob &vertex, const RHIShaderBlob &fragment,
		const RHIShaderBlob &geometry, const D3D12ShaderModuleReflection &reflection)
	{
		auto module = std::make_shared<D3D12ShaderModule>();
		if (!module->Initialize(device, name, vertex, fragment, geometry, reflection))
			return nullptr;
		return module;
	}

	std::shared_ptr<D3D12ShaderModule> D3D12ShaderModule::CreateCompute(ID3D12Device *device,
		const std::string &name, const RHIShaderBlob &compute,
		const D3D12ShaderModuleReflection &reflection)
	{
		auto module = std::make_shared<D3D12ShaderModule>();
		if (!module->InitializeCompute(device, name, compute, reflection))
			return nullptr;
		return module;
	}

	bool D3D12ShaderModule::Initialize(ID3D12Device *device, const std::string &name,
		const RHIShaderBlob &vertex, const RHIShaderBlob &fragment,
		const RHIShaderBlob &geometry, const D3D12ShaderModuleReflection &reflection)
	{
		m_VertexDxil.clear();
		m_VertexOffscreenDxil.clear();
		m_FragmentDxil.clear();
		m_ComputeDxil.clear();
		m_RootSignature.Reset();
		m_IsCompute = false;

		auto fail = [&](const std::string &reason) -> bool
		{
			m_Valid = false;
			m_RootSignature.Reset();
			m_Error = name + ": " + reason;
			FURYE << m_Error;
			return false;
		};

		if (!geometry.Data.empty())
			return fail("geometry shader stage is not supported by the D3D12 RHI");
		if (!device)
			return fail("null ID3D12Device");
		if (vertex.Data.empty() || fragment.Data.empty())
			return fail("vertex and fragment DXIL blobs are required");

		std::string error;
		if (!IsValidSignedDxilContainer(vertex.Data, error))
			return fail("vertex " + error);
		if (!IsValidSignedDxilContainer(fragment.Data, error))
			return fail("fragment " + error);

		m_VertexDxil = vertex.Data;
		m_FragmentDxil = fragment.Data;
		m_VertexOffscreenDxil = reflection.vertexOffscreenDxil;
		if (!m_VertexOffscreenDxil.empty() && !IsValidSignedDxilContainer(m_VertexOffscreenDxil, error))
			return fail("offscreen vertex " + error);

		return InitializeInternal(device, name, reflection);
	}

	bool D3D12ShaderModule::InitializeCompute(ID3D12Device *device, const std::string &name,
		const RHIShaderBlob &compute, const D3D12ShaderModuleReflection &reflection)
	{
		m_VertexDxil.clear();
		m_VertexOffscreenDxil.clear();
		m_FragmentDxil.clear();
		m_ComputeDxil.clear();
		m_RootSignature.Reset();
		m_IsCompute = true;

		auto fail = [&](const std::string &reason) -> bool
		{
			m_Valid = false;
			m_RootSignature.Reset();
			m_Error = name + ": " + reason;
			FURYE << m_Error;
			return false;
		};

		if (!device)
			return fail("null ID3D12Device");
		std::string error;
		if (compute.Data.empty() || !IsValidSignedDxilContainer(compute.Data, error))
			return fail(compute.Data.empty() ? "compute DXIL blob is required" : "compute " + error);
		m_ComputeDxil = compute.Data;

		return InitializeInternal(device, name, reflection);
	}

	bool D3D12ShaderModule::InitializeInternal(ID3D12Device *device, const std::string &name,
		const D3D12ShaderModuleReflection &reflection)
	{
		m_Valid = false;
		m_Error.clear();
		m_Sidecar = D3D12ShaderSidecar();
		m_RootLayout = D3D12RootLayout();
		m_RootLayoutCacheKey.clear();
		m_RootSignature.Reset();
		m_RootSignatureCache.reset();
		m_ResourceBindings.clear();
		m_RootConstantParameterIndex = -1;
		m_Uniforms.clear();
		m_UniformIndex.clear();
		m_AttribLocations.clear();
		m_HasSourceVertexInputAliases = false;

		auto fail = [&](const std::string &reason) -> bool
		{
			m_Error = name + ": " + reason;
			FURYE << m_Error;
			return false;
		};

		std::string error;
		D3D12ShaderSidecar sidecar;
		if (!reflection.sidecarJson.empty())
		{
			if (!DeserializeD3D12Sidecar(reflection.sidecarJson, sidecar, error))
				return fail("sidecar deserialize failed: " + error);
		}
		else if (reflection.sidecar != nullptr)
		{
			sidecar = *reflection.sidecar;
		}
		else
		{
			return fail("missing D3D12 sidecar; pass .refl bytes in D3D12ShaderModuleReflection::sidecarJson");
		}

		if (!ValidateD3D12Sidecar(sidecar, error, reflection.limits))
			return fail("sidecar validation failed: " + error);

		uint32_t stageMask = 0;
		for (const auto &s : sidecar.stages)
			stageMask |= s.stage;
		if (m_IsCompute)
		{
			if (stageMask != D3D12_SIDECAR_STAGE_COMPUTE)
				return fail("compute module requires a compute-only sidecar");
		}
		else if (stageMask != (D3D12_SIDECAR_STAGE_VERTEX | D3D12_SIDECAR_STAGE_FRAGMENT))
		{
			return fail("graphics module requires vertex+fragment stages in sidecar");
		}

		if (!BuildD3D12RootLayout(sidecar, m_RootLayout, error, reflection.limits))
			return fail("root layout build failed: " + error);
		m_RootLayoutCacheKey = MakeD3D12RootLayoutCacheKey(m_RootLayout);

		m_Sidecar = std::move(sidecar);
		m_Name = name;

		m_RootSignatureCache = reflection.rootSignatureCache
			? reflection.rootSignatureCache : D3D12RootSignatureCache::DefaultCache();
		m_RootSignature = m_RootSignatureCache->GetOrCreate(device, m_RootLayout, error);
		if (!m_RootSignature)
			return fail("root signature creation failed: " + error);

		if (!BuildResourceBindingsAndUniforms(error))
			return fail(error);

		if (!m_IsCompute)
		{
			for (const auto &s : m_Sidecar.vertexSemantics)
			{
				if (s.name.compare(0, 3, "SV_") == 0 || s.systemValueType != 0 || s.name.empty())
					continue;
				const int location = static_cast<int>(s.index);
				m_AttribLocations.emplace(s.name + std::to_string(s.index), location);
				m_AttribLocations.emplace(s.name, location);
			}
			for (const auto &alias : m_Sidecar.vertexInputAliases)
				if (!alias.first.empty()) m_AttribLocations[alias.first] = static_cast<int>(alias.second);
			for (const auto &alias : reflection.vertexInputAliases)
				if (!alias.first.empty() && alias.second >= 0)
					m_AttribLocations[alias.first] = alias.second;
			m_HasSourceVertexInputAliases = !m_Sidecar.vertexInputAliases.empty()
				|| !reflection.vertexInputAliases.empty();
		}

		++m_ContentVersion;
		m_Valid = true;
		return true;
	}

	bool D3D12ShaderModule::BuildResourceBindingsAndUniforms(std::string &error)
	{
		m_ResourceBindings.assign(m_Sidecar.resources.size(), D3D12ResourceBinding());
		const auto &layout = m_RootLayout;
		const auto &contract = m_Sidecar.rootConstants;

		m_RootConstantParameterIndex = -1;
		if (contract.enabled)
		{
			for (size_t i = 0; i < layout.parameters.size(); ++i)
			{
				const auto &p = layout.parameters[i];
				if (p.type == D3D12_SIDECAR_ROOT_PARAM_CONSTANTS &&
					p.shaderRegister == contract.bindPoint && p.registerSpace == contract.space)
				{
					m_RootConstantParameterIndex = static_cast<int32_t>(i);
					break;
				}
			}
			if (m_RootConstantParameterIndex < 0)
			{
				error = "root constant parameter missing from built layout";
				return false;
			}
		}

		for (size_t i = 0; i < m_Sidecar.resources.size(); ++i)
		{
			const auto &r = m_Sidecar.resources[i];
			D3D12ResourceBinding rb;
			rb.resourceIndex = static_cast<uint32_t>(i);
			rb.descriptorCount = r.bindCount;
			if (r.isRootConstants)
			{
				rb.isRootConstants = true;
				rb.rootParameterIndex = m_RootConstantParameterIndex;
				if (rb.rootParameterIndex < 0)
				{
					error = "resource '" + r.name + "' marked root constants without contract";
					return false;
				}
			}
			else if (r.isGlobals)
			{
				rb.isRootCbv = true;
				const uint32_t vis = D3D12SidecarShaderVisibility(r.stageVisibility);
				for (size_t pi = 0; pi < layout.parameters.size(); ++pi)
				{
					const auto &p = layout.parameters[pi];
					if (p.type == D3D12_SIDECAR_ROOT_PARAM_CBV && p.shaderRegister == r.bindPoint &&
						p.registerSpace == r.space && p.shaderVisibility == vis)
					{
						rb.rootParameterIndex = static_cast<int32_t>(pi);
						break;
					}
				}
				if (rb.rootParameterIndex < 0)
				{
					error = "root CBV parameter missing for globals resource '" + r.name + "'";
					return false;
				}
			}
			else
			{
				const uint32_t vis = D3D12SidecarShaderVisibility(r.stageVisibility);
				const uint32_t rangeType = RangeTypeForNamespace(r.ns);
				const uint64_t resEnd = static_cast<uint64_t>(r.bindPoint) + r.bindCount;
				for (size_t pi = 0; pi < layout.parameters.size() && rb.rootParameterIndex < 0; ++pi)
				{
					const auto &p = layout.parameters[pi];
					if (p.type != D3D12_SIDECAR_ROOT_PARAM_TABLE || p.shaderVisibility != vis)
						continue;
					for (size_t ri = 0; ri < p.ranges.size(); ++ri)
					{
						const auto &range = p.ranges[ri];
						const uint64_t rangeEnd = static_cast<uint64_t>(range.baseShaderRegister) +
							range.numDescriptors;
						if (range.rangeType == rangeType && range.registerSpace == r.space &&
							r.bindPoint >= range.baseShaderRegister && resEnd <= rangeEnd)
						{
							rb.rootParameterIndex = static_cast<int32_t>(pi);
							rb.rangeIndex = static_cast<int32_t>(ri);
							rb.descriptorOffset = range.offsetInDescriptorsFromTableStart +
								(r.bindPoint - range.baseShaderRegister);
							break;
						}
					}
				}
				if (rb.rootParameterIndex < 0)
				{
					error = "descriptor table range missing for resource '" + r.name + "'";
					return false;
				}
			}
			m_ResourceBindings[i] = rb;
		}

		auto makeLocation = [&](size_t ri, int32_t mi) -> D3D12UniformLocation
		{
			const auto &r = m_Sidecar.resources[ri];
			const D3D12ResourceBinding &rb = m_ResourceBindings[ri];
			D3D12UniformLocation loc;
			loc.resourceIndex = static_cast<uint32_t>(ri);
			loc.memberIndex = mi;
			loc.rootParameterIndex = rb.rootParameterIndex;
			loc.usesRootParameter = rb.isRootCbv || rb.isRootConstants;
			loc.descriptorOffset = rb.descriptorOffset;
			loc.descriptorCount = rb.descriptorCount;
			loc.bindPoint = r.bindPoint;
			loc.space = r.space;
			loc.stageVisibility = r.stageVisibility;
			if (mi >= 0)
			{
				const auto &m = r.members[static_cast<size_t>(mi)];
				loc.offset = m.offset;
				loc.size = m.size;
				loc.typeClass = m.typeClass;
				loc.type = m.type;
				loc.rows = m.rows;
				loc.columns = m.columns;
				loc.elements = m.elements;
			}
			else if (r.ns == 'b')
			{
				loc.size = r.cbvSize;
			}
			return loc;
		};

		// Globals CBVs merge locations by member name across stage-separated spaces (VS space0, PS space1).
		for (size_t i = 0; i < m_Sidecar.resources.size(); ++i)
		{
			const auto &r = m_Sidecar.resources[i];
			if (r.isRootConstants)
				continue;
			if (r.ns == 'b')
			{
				D3D12UniformInfo cbInfo;
				cbInfo.name = r.name;
				cbInfo.kind = D3D12UniformKind::ConstantBuffer;
				cbInfo.locations.push_back(makeLocation(i, -1));
				RegisterUniform(cbInfo, { r.name });

				for (size_t mi = 0; mi < r.members.size(); ++mi)
				{
					const auto &m = r.members[mi];
					if (m.name.empty() && m.logicalName.empty())
						continue;
					D3D12UniformInfo info;
					info.name = !m.logicalName.empty() ? m.logicalName : m.name;
					info.kind = D3D12UniformKind::ConstantBufferMember;
					info.locations.push_back(makeLocation(i, static_cast<int32_t>(mi)));
					std::vector<std::string> aliases;
					if (!m.logicalName.empty()) aliases.push_back(m.logicalName);
					if (!m.name.empty() && m.name != m.logicalName) aliases.push_back(m.name);
					RegisterUniform(info, aliases);
				}
			}
			else
			{
				D3D12UniformInfo info;
				info.name = r.name;
				info.kind = r.ns == 't' ? D3D12UniformKind::Texture :
					(r.ns == 's' ? D3D12UniformKind::Sampler : D3D12UniformKind::UnorderedAccess);
				info.locations.push_back(makeLocation(i, -1));
				RegisterUniform(info, { r.name });
			}
		}

		if (contract.enabled)
		{
			uint32_t backingIndex = 0;
			for (size_t i = 0; i < m_ResourceBindings.size(); ++i)
				if (m_ResourceBindings[i].isRootConstants) backingIndex = static_cast<uint32_t>(i);
			D3D12UniformLocation loc;
			loc.resourceIndex = backingIndex;
			loc.offset = 0;
			loc.size = contract.num32BitValues * 4;
			loc.rootParameterIndex = m_RootConstantParameterIndex;
			loc.usesRootParameter = true;
			loc.bindPoint = contract.bindPoint;
			loc.space = contract.space;
			loc.stageVisibility = contract.stageVisibility;
			D3D12UniformInfo info;
			info.name = contract.name;
			info.kind = D3D12UniformKind::RootConstant;
			info.locations.push_back(loc);
			RegisterUniform(info, { contract.name });
		}
		return true;
	}

	bool D3D12ShaderModule::RegisterUniform(const D3D12UniformInfo &info,
		const std::vector<std::string> &aliases)
	{
		std::vector<std::string> validAliases;
		for (const auto &a : aliases)
			if (!a.empty() && std::find(validAliases.begin(), validAliases.end(), a) == validAliases.end())
				validAliases.push_back(a);
		if (validAliases.empty())
			return false;

		RHIUniformHandle handle = -1;
		for (const auto &a : validAliases)
		{
			auto it = m_UniformIndex.find(a);
			if (it != m_UniformIndex.end())
			{
				handle = it->second;
				break;
			}
		}

		if (handle >= 0)
		{
			auto &dst = m_Uniforms[static_cast<size_t>(handle)];
			for (const auto &loc : info.locations)
			{
				bool exists = false;
				for (const auto &cur : dst.locations)
					if (cur.resourceIndex == loc.resourceIndex && cur.memberIndex == loc.memberIndex)
					{
						exists = true;
						break;
					}
				if (!exists)
					dst.locations.push_back(loc);
			}
			for (const auto &a : validAliases)
				m_UniformIndex.emplace(a, handle);
			return true;
		}

		D3D12UniformInfo copy = info;
		if (copy.name.empty()) copy.name = validAliases.front();
		handle = static_cast<RHIUniformHandle>(m_Uniforms.size());
		m_Uniforms.push_back(std::move(copy));
		for (const auto &a : validAliases)
			m_UniformIndex.emplace(a, handle);
		return true;
	}

	RHIUniformHandle D3D12ShaderModule::ResolveUniform(const std::string &name)
	{
		auto it = m_UniformIndex.find(name);
		return it != m_UniformIndex.end() ? it->second : static_cast<RHIUniformHandle>(-1);
	}

	int D3D12ShaderModule::ResolveAttribLocation(const std::string &name)
	{
		auto it = m_AttribLocations.find(name);
		if (it != m_AttribLocations.end())
			return it->second;

		const std::string prefix = "TEXCOORD";
		if (name.size() > prefix.size() && name.compare(0, prefix.size(), prefix) == 0)
		{
			const std::string digits = name.substr(prefix.size());
			uint64_t value = 0;
			for (char c : digits)
			{
				if (c < '0' || c > '9') return -1;
				value = value * 10 + static_cast<uint64_t>(c - '0');
				if (value > 0x7fffffffULL) return -1;
			}
			for (const auto &s : m_Sidecar.vertexSemantics)
				if (s.name == "TEXCOORD" && s.index == value && s.systemValueType == 0)
					return static_cast<int>(value);
		}
		return -1;
	}

	D3D12_SHADER_BYTECODE D3D12ShaderModule::GetVertexBytecode(bool offscreen) const
	{
		return MakeBytecode(GetVertexDxil(offscreen));
	}

	D3D12_SHADER_BYTECODE D3D12ShaderModule::GetFragmentBytecode() const
	{
		return MakeBytecode(m_FragmentDxil);
	}

	D3D12_SHADER_BYTECODE D3D12ShaderModule::GetComputeBytecode() const
	{
		return MakeBytecode(m_ComputeDxil);
	}

	const std::vector<unsigned char> &D3D12ShaderModule::GetVertexDxil(bool offscreen) const
	{
		return offscreen ? m_VertexOffscreenDxil : m_VertexDxil;
	}

	long D3D12ShaderModule::FindResourceIndex(const std::string &name, char ns) const
	{
		for (size_t i = 0; i < m_Sidecar.resources.size(); ++i)
		{
			const auto &r = m_Sidecar.resources[i];
			if ((ns == 0 || r.ns == ns) && r.name == name)
				return static_cast<long>(i);
		}
		return -1;
	}

	const D3D12SidecarResource *D3D12ShaderModule::FindGlobalsCbv(uint32_t stageBit) const
	{
		for (const auto &r : m_Sidecar.resources)
			if (r.isGlobals && (r.stageVisibility & stageBit) != 0)
				return &r;
		return nullptr;
	}

	const D3D12UniformInfo *D3D12ShaderModule::GetUniformInfo(RHIUniformHandle handle) const
	{
		if (handle < 0 || static_cast<size_t>(handle) >= m_Uniforms.size())
			return nullptr;
		return &m_Uniforms[static_cast<size_t>(handle)];
	}
}

#endif // FURY_RHI_D3D12
