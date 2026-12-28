#include "Fury/RHI/D3D12/D3D12ShaderReflection.h"

#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

#if PLATFORM_WINDOWS && (!defined(FURY_D3D12_REFLECTION_HOST) || FURY_D3D12_REFLECTION_HOST)
#define FURY_D3D12_SIDECAR_HAS_DXC 1
#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>
#include <dxcapi.h>
#include <d3d12shader.h>
#else
#define FURY_D3D12_SIDECAR_HAS_DXC 0
#endif

namespace fury
{
	namespace
	{
		constexpr uint32_t kSitCBuffer = 0;
		constexpr uint32_t kSitTBuffer = 1;
		constexpr uint32_t kSitTexture = 2;
		constexpr uint32_t kSitSampler = 3;
		constexpr uint32_t kSitUavRwTyped = 4;
		constexpr uint32_t kSitStructured = 5;
		constexpr uint32_t kSitUavRwStructured = 6;
		constexpr uint32_t kSitByteAddress = 7;
		constexpr uint32_t kSitUavRwByteAddress = 8;

		constexpr uint32_t kCtCBuffer = 0;
		constexpr uint32_t kCtResourceBindInfo = 3;
		constexpr uint32_t kSifComparisonSampler = 0x2;
		constexpr uint64_t kFeatureResourceHeapIndexing = 0x02000000ULL;
		constexpr uint64_t kFeatureSamplerHeapIndexing = 0x04000000ULL;

		constexpr uint32_t kHardwareMaxRootDwords = 64;
		constexpr uint64_t kHardwareMaxCbvSrvUavDescriptors = 1000000;
		constexpr uint64_t kHardwareMaxSamplerDescriptors = 2048;
		constexpr uint64_t kHardwareMaxCbvSize = 65536;
		constexpr uint32_t kReservedSpaceStart = 0xfffffff0u;
		constexpr size_t kMaxSidecarJsonBytes = 16u * 1024u * 1024u;
		constexpr const char *kSidecarFormat = "fury.d3d12.sidecar";

		char NamespaceForInputType(uint32_t inputType)
		{
			switch (inputType)
			{
			case kSitCBuffer: return 'b';
			case kSitTexture:
			case kSitStructured:
			case kSitByteAddress:
				return 't';
			case kSitUavRwTyped:
			case kSitUavRwStructured:
			case kSitUavRwByteAddress:
				return 'u';
			case kSitSampler: return 's';
			default: return 0;
			}
		}

		bool IsBufferStorageType(uint32_t inputType)
		{
			return inputType == kSitStructured || inputType == kSitByteAddress ||
				inputType == kSitUavRwStructured || inputType == kSitUavRwByteAddress ||
				inputType == kSitUavRwTyped;
		}

		uint32_t RangeTypeForResource(const D3D12SidecarResource &r)
		{
			if (r.ns == 'b') return D3D12_SIDECAR_RANGE_CBV;
			if (r.ns == 't') return D3D12_SIDECAR_RANGE_SRV;
			if (r.ns == 'u') return D3D12_SIDECAR_RANGE_UAV;
			return D3D12_SIDECAR_RANGE_SAMPLER;
		}

		std::string Trim(const std::string &s)
		{
			size_t a = 0, b = s.size();
			while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
			while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
			return s.substr(a, b - a);
		}

		bool StartsWith(const std::string &s, const std::string &prefix)
		{
			return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
		}

		std::string U64String(uint64_t v)
		{
			return std::to_string(v);
		}

		bool ParseProfile(const std::string &profile, uint32_t &outStage, uint32_t &outShverType,
			uint32_t &outMajor, uint32_t &outMinor)
		{
			const size_t u1 = profile.find('_');
			const size_t u2 = u1 == std::string::npos ? std::string::npos : profile.find('_', u1 + 1);
			if (u1 != 2 || u2 == std::string::npos || u2 + 1 >= profile.size()) return false;
			const std::string prefix = profile.substr(0, u1);
			uint32_t shver = 0, stage = 0;
			if (prefix == "vs") { shver = 1; stage = D3D12_SIDECAR_STAGE_VERTEX; }
			else if (prefix == "ps") { shver = 0; stage = D3D12_SIDECAR_STAGE_FRAGMENT; }
			else if (prefix == "cs") { shver = 5; stage = D3D12_SIDECAR_STAGE_COMPUTE; }
			else return false;

			const std::string majorStr = profile.substr(u1 + 1, u2 - u1 - 1);
			const std::string minorStr = profile.substr(u2 + 1);
			if (majorStr.empty() || minorStr.empty()) return false;
			for (size_t i = 0; i < majorStr.size(); ++i)
				if (!std::isdigit(static_cast<unsigned char>(majorStr[i]))) return false;
			for (size_t i = 0; i < minorStr.size(); ++i)
				if (!std::isdigit(static_cast<unsigned char>(minorStr[i]))) return false;
			const unsigned long major = std::strtoul(majorStr.c_str(), nullptr, 10);
			const unsigned long minor = std::strtoul(minorStr.c_str(), nullptr, 10);
			if (major > 15 || minor > 15) return false;
			outStage = stage;
			outShverType = shver;
			outMajor = static_cast<uint32_t>(major);
			outMinor = static_cast<uint32_t>(minor);
			return true;
		}

		bool CheckStageSet(const std::vector<D3D12ShaderStageSidecar> &stages, std::string &error)
		{
			if (stages.empty())
			{
				error = "sidecar has no stages";
				return false;
			}
			uint32_t seen = 0;
			for (const auto &s : stages)
			{
				if (s.stage != D3D12_SIDECAR_STAGE_VERTEX && s.stage != D3D12_SIDECAR_STAGE_FRAGMENT &&
					s.stage != D3D12_SIDECAR_STAGE_COMPUTE)
				{
					error = "unsupported stage value " + U64String(s.stage);
					return false;
				}
				if (seen & s.stage)
				{
					error = "duplicate stage sidecar for stage " + U64String(s.stage);
					return false;
				}
				seen |= s.stage;
			}
			if ((seen & D3D12_SIDECAR_STAGE_COMPUTE) && (seen & ~D3D12_SIDECAR_STAGE_COMPUTE))
			{
				error = "compute stage cannot be merged into a graphics sidecar";
				return false;
			}
			return true;
		}

		bool CheckResourceSet(const std::vector<D3D12SidecarResource> &resources,
			const D3D12SidecarLimits &limits, std::string &error)
		{
			const uint64_t maxCbv = (std::min)(limits.maxCbvSize, kHardwareMaxCbvSize);
			std::set<std::tuple<char, uint32_t, std::string>> names;
			for (const auto &r : resources)
			{
				const char expectedNs = NamespaceForInputType(r.inputType);
				if (expectedNs == 0)
				{
					error = "unsupported resource type " + U64String(r.inputType) + " for '" + r.name + "'";
					return false;
				}
				if (r.ns != expectedNs || r.ns == '?')
				{
					error = "resource '" + r.name + "' namespace does not match input type";
					return false;
				}
				if (r.name.empty())
				{
					error = "resource has empty name";
					return false;
				}
				if (r.bindCount == 0)
				{
					error = "resource '" + r.name + "' has zero bindCount";
					return false;
				}
				if (static_cast<uint64_t>(r.bindPoint) + r.bindCount > 0x100000000ULL)
				{
					error = "register range overflow for resource '" + r.name + "'";
					return false;
				}
				if (r.space >= kReservedSpaceStart)
				{
					error = "reserved register space for resource '" + r.name + "'";
					return false;
				}
				if (r.inputType == kSitTexture && (r.dimension < 2 || r.dimension > 10))
				{
					error = "unsupported resource '" + r.name + "' texture dimension " +
						U64String(r.dimension);
					return false;
				}
				if (r.ns == 'b')
				{
					if (r.cbvSize == 0 || r.cbvSize > maxCbv)
					{
						error = "CBV '" + r.name + "' size " + U64String(r.cbvSize) +
							" outside valid range (1.." + U64String(maxCbv) + ")";
						return false;
					}
					for (size_t i = 0; i < r.members.size(); ++i)
					{
						const auto &m = r.members[i];
						if (m.name.empty() || m.size == 0 ||
							static_cast<uint64_t>(m.offset) + m.size > r.cbvSize)
						{
							error = "CBV member '" + m.name + "' range [" + U64String(m.offset) + ", " +
								U64String(static_cast<uint64_t>(m.offset) + m.size) + ") exceeds CBV '" +
								r.name + "' size " + U64String(r.cbvSize);
							return false;
						}
						if (m.defaultBytes.size() > m.size ||
							static_cast<uint64_t>(m.offset) + m.defaultBytes.size() > r.cbvSize)
						{
							error = "CBV member '" + m.name + "' default byte count " +
								U64String(m.defaultBytes.size()) + " exceeds member size " + U64String(m.size);
							return false;
						}
						for (size_t j = 0; j < i; ++j)
						{
							const auto &p = r.members[j];
							if (p.name == m.name)
							{
								error = "duplicate CBV member name '" + m.name + "' in '" + r.name + "'";
								return false;
							}
							if (m.offset < p.offset + p.size && p.offset < m.offset + m.size)
							{
								error = "overlapping CBV members '" + m.name + "' and '" + p.name +
									"' in CBV '" + r.name + "'";
								return false;
							}
						}
					}
				}
				else if (r.cbvSize != 0 || !r.members.empty())
				{
					error = "non-CBV resource '" + r.name + "' carries CBV layout fields";
					return false;
				}
				if (!names.insert({ r.ns, r.space, r.name }).second)
				{
					error = "duplicate resource name '" + r.name + "' in namespace '" +
						std::string(1, r.ns) + "' space " + U64String(r.space);
					return false;
				}
			}

			for (size_t i = 0; i < resources.size(); ++i)
			{
				for (size_t j = i + 1; j < resources.size(); ++j)
				{
					const auto &a = resources[i];
					const auto &b = resources[j];
					if (a.ns != b.ns || a.space != b.space) continue;
					const uint64_t a0 = a.bindPoint, a1 = a0 + a.bindCount;
					const uint64_t b0 = b.bindPoint, b1 = b0 + b.bindCount;
					if (a0 < b1 && b0 < a1)
					{
						error = "register collision in namespace '" + std::string(1, a.ns) + "' space " +
							U64String(a.space) + ": '" + a.name + "' [" + U64String(a0) + "," + U64String(a1) +
							") overlaps '" + b.name + "' [" + U64String(b0) + "," + U64String(b1) + ")";
						return false;
					}
				}
			}
			return true;
		}

		bool ValidateContractShape(const D3D12RootConstantContract &contract, std::string &error)
		{
			if (!contract.enabled)
			{
				return true;
			}
			if (contract.num32BitValues == 0 || contract.num32BitValues > kHardwareMaxRootDwords)
			{
				if (contract.num32BitValues == 0)
				{
					error = "root-constant contract has zero num32BitValues";
					return false;
				}
			}
			if (contract.num32BitValues > kHardwareMaxRootDwords)
			{
				error = "root-constant contract num32BitValues " + U64String(contract.num32BitValues) +
					" exceeds 64-DWORD root signature budget";
				return false;
			}
			if (contract.name.empty())
			{
				error = "root-constant contract has empty name";
				return false;
			}
			if (contract.stageVisibility == 0 || (contract.stageVisibility & ~7u) != 0)
			{
				error = "root-constant contract has invalid stageVisibility mask";
				return false;
			}
			if (contract.space >= kReservedSpaceStart ||
				static_cast<uint64_t>(contract.bindPoint) + 1 > 0x100000000ULL)
			{
				error = "root-constant contract register/space out of range";
				return false;
			}
			return true;
		}

		bool ValidateSamplerPairsForResources(const std::vector<D3D12SidecarResource> &resources,
			const std::vector<D3D12SidecarSamplerPair> &pairs, uint32_t allowedVisibility, std::string &error)
		{
			for (const auto &p : pairs)
			{
				if (p.stageVisibility == 0 || (p.stageVisibility & ~allowedVisibility) != 0)
				{
					error = "sampler pair for texture '" + p.textureName + "' has invalid stageVisibility";
					return false;
				}
				const D3D12SidecarResource *tex = nullptr;
				for (const auto &r : resources)
				{
					if (r.ns == 't' && r.inputType == kSitTexture && r.name == p.textureName &&
						r.bindPoint == p.textureRegister && r.space == p.textureSpace)
						tex = &r;
				}
				if (!tex)
				{
					error = "sampler pair references non-reflected texture '" + p.textureName + "'";
					return false;
				}
				if (p.pairSource.empty())
				{
					error = "sampler pair has empty pairSource";
					return false;
				}
				if (p.samplerless)
				{
					if (!p.samplerName.empty())
					{
						error = "samplerless pair for texture '" + p.textureName + "' names a sampler";
						return false;
					}
				}
				else
				{
					if (p.samplerName.empty())
					{
						error = "non-samplerless pair for texture '" + p.textureName + "' has empty samplerName";
						return false;
					}
					bool foundSampler = false;
					for (const auto &r : resources)
					{
						if (r.ns == 's' && r.name == p.samplerName &&
							r.bindPoint == p.samplerRegister && r.space == p.samplerSpace &&
							(r.stageVisibility & p.stageVisibility) != 0)
							foundSampler = true;
					}
					if (!foundSampler)
					{
						error = "sampler pair names inactive/unreflected sampler '" + p.samplerName +
							"' for texture '" + p.textureName + "'";
						return false;
					}
				}
			}

			for (const auto &r : resources)
			{
				if (r.ns != 't' || r.inputType != kSitTexture) continue;
				uint32_t covered = 0;
				for (const auto &p : pairs)
					if (p.textureRegister == r.bindPoint && p.textureSpace == r.space)
						covered |= p.stageVisibility;
				if ((covered & r.stageVisibility) != r.stageVisibility)
				{
					error = "texture '" + r.name + "' lacks sampler-pair/samplerless metadata for its stages";
					return false;
				}
			}
			return true;
		}

		bool CheckSameNameSpaceBindings(const std::vector<D3D12SidecarResource> &resources, std::string &error)
		{
			std::map<std::tuple<char, uint32_t, std::string>, uint32_t> bindingByName;
			for (const auto &r : resources)
			{
				auto key = std::make_tuple(r.ns, r.space, r.name);
				auto it = bindingByName.find(key);
				if (it != bindingByName.end() && it->second != r.bindPoint)
				{
					error = "resource '" + r.name + "' has conflicting register bindings in space " +
						U64String(r.space) + " (" + U64String(it->second) + " vs " + U64String(r.bindPoint) + ")";
					return false;
				}
				bindingByName[key] = r.bindPoint;
			}
			return true;
		}

		bool SameMember(const D3D12SidecarMember &a, const D3D12SidecarMember &b, bool &defaultConflict)
		{
			defaultConflict = false;
			if (a.name != b.name || a.logicalName != b.logicalName || a.offset != b.offset ||
				a.size != b.size || a.typeClass != b.typeClass || a.type != b.type ||
				a.rows != b.rows || a.columns != b.columns || a.elements != b.elements)
				return false;
			if (!a.defaultBytes.empty() && !b.defaultBytes.empty() && a.defaultBytes != b.defaultBytes)
			{
				defaultConflict = true;
				return false;
			}
			return true;
		}

		bool SameResource(const D3D12SidecarResource &a, const D3D12SidecarResource &b)
		{
			if (a.name != b.name || a.inputType != b.inputType || a.ns != b.ns ||
				a.bindPoint != b.bindPoint || a.bindCount != b.bindCount || a.space != b.space ||
				a.stageVisibility != b.stageVisibility || a.dimension != b.dimension ||
				a.uFlags != b.uFlags || a.returnType != b.returnType || a.numSamples != b.numSamples ||
				a.uID != b.uID || a.comparison != b.comparison || a.isGlobals != b.isGlobals ||
				a.isRootConstants != b.isRootConstants || a.cbvSize != b.cbvSize ||
				a.structureStride != b.structureStride || a.storageBinding != b.storageBinding ||
				a.members.size() != b.members.size())
				return false;
			for (size_t i = 0; i < a.members.size(); ++i)
			{
				const auto &x = a.members[i];
				const auto &y = b.members[i];
				if (x.name != y.name || x.logicalName != y.logicalName || x.offset != y.offset ||
					x.size != y.size || x.typeClass != y.typeClass || x.type != y.type ||
					x.rows != y.rows || x.columns != y.columns || x.elements != y.elements ||
					x.defaultBytes != y.defaultBytes)
					return false;
			}
			return true;
		}

		bool SamePair(const D3D12SidecarSamplerPair &a, const D3D12SidecarSamplerPair &b)
		{
			return a.textureName == b.textureName && a.textureRegister == b.textureRegister &&
				a.textureSpace == b.textureSpace && a.samplerName == b.samplerName &&
				a.samplerRegister == b.samplerRegister && a.samplerSpace == b.samplerSpace &&
				a.stageVisibility == b.stageVisibility && a.pairSource == b.pairSource &&
				a.samplerless == b.samplerless && a.comparison == b.comparison &&
				a.hasSourceSamplerFallback == b.hasSourceSamplerFallback &&
				a.sourceSamplerName == b.sourceSamplerName &&
				a.sourceSamplerRegister == b.sourceSamplerRegister &&
				a.sourceSamplerSpace == b.sourceSamplerSpace;
		}

		bool SameSemantic(const D3D12SidecarSemantic &a, const D3D12SidecarSemantic &b)
		{
			return a.name == b.name && a.index == b.index && a.reg == b.reg && a.mask == b.mask &&
				a.componentType == b.componentType && a.systemValueType == b.systemValueType;
		}

		bool BuildRootLayoutFromParts(const std::vector<D3D12SidecarResource> &resources,
			const D3D12RootConstantContract &contract, const D3D12SidecarLimits &limits,
			uint32_t stageVisibility, D3D12RootLayout &out, std::string &error)
		{
			if (!ValidateContractShape(contract, error)) return false;
			out = D3D12RootLayout();
			out.rootSignatureFlags = (stageVisibility & D3D12_SIDECAR_STAGE_VERTEX) != 0 ? 1u : 0u;

			const uint32_t maxRootDwords = (std::min)(limits.maxRootDwords, kHardwareMaxRootDwords);
			const uint64_t maxCsu = (std::min)(limits.maxCbvSrvUavDescriptors, kHardwareMaxCbvSrvUavDescriptors);
			const uint64_t maxSamp = (std::min)(limits.maxSamplerDescriptors, kHardwareMaxSamplerDescriptors);

			if (contract.enabled)
			{
				D3D12RootLayoutParameter p;
				p.type = D3D12_SIDECAR_ROOT_PARAM_CONSTANTS;
				p.shaderVisibility = D3D12SidecarShaderVisibility(contract.stageVisibility);
				p.shaderRegister = contract.bindPoint;
				p.registerSpace = contract.space;
				p.num32BitValues = contract.num32BitValues;
				out.parameters.push_back(p);
				out.summary.rootConstantDwords = contract.num32BitValues;
				out.summary.rootDwords += contract.num32BitValues;
			}

			std::vector<const D3D12SidecarResource *> globalsCbvs;
			using GroupKey = std::tuple<uint32_t, uint32_t, uint32_t>;
			std::map<GroupKey, std::vector<std::pair<uint32_t, uint32_t>>> groups;
			for (const auto &r : resources)
			{
				if (r.isGlobals)
				{
					if (r.ns != 'b')
					{
						error = "non-CBV resource '" + r.name + "' marked isGlobals";
						return false;
					}
					globalsCbvs.push_back(&r);
					continue;
				}
				if (r.isRootConstants) continue;
				const uint32_t vis = D3D12SidecarShaderVisibility(r.stageVisibility);
				const uint32_t rangeType = RangeTypeForResource(r);
				groups[{ vis, rangeType, r.space }].push_back(
					{ r.bindPoint, static_cast<uint32_t>(static_cast<uint64_t>(r.bindPoint) + r.bindCount) });
			}

			std::sort(globalsCbvs.begin(), globalsCbvs.end(), [](const D3D12SidecarResource *a, const D3D12SidecarResource *b)
				{ return a->space != b->space ? a->space < b->space : a->bindPoint < b->bindPoint; });
			for (const auto *r : globalsCbvs)
			{
				D3D12RootLayoutParameter p;
				p.type = D3D12_SIDECAR_ROOT_PARAM_CBV;
				p.shaderVisibility = D3D12SidecarShaderVisibility(r->stageVisibility);
				p.shaderRegister = r->bindPoint;
				p.registerSpace = r->space;
				out.parameters.push_back(p);
				++out.summary.rootCbvCount;
				out.summary.rootDwords += 2;
			}

			for (const auto &kv : groups)
			{
				const uint32_t vis = std::get<0>(kv.first);
				const uint32_t rangeType = std::get<1>(kv.first);
				const uint32_t space = std::get<2>(kv.first);
				auto intervals = kv.second;
				std::sort(intervals.begin(), intervals.end());

				D3D12RootLayoutParameter p;
				p.type = D3D12_SIDECAR_ROOT_PARAM_TABLE;
				p.shaderVisibility = vis;
				uint32_t offsetInTable = 0;
				for (size_t i = 0; i < intervals.size(); ++i)
				{
					uint32_t start = intervals[i].first;
					uint32_t end = intervals[i].second;
					while (i + 1 < intervals.size() && intervals[i + 1].first <= end)
					{
						end = (std::max)(end, intervals[i + 1].second);
						++i;
					}
					D3D12RootLayoutRange range;
					range.rangeType = rangeType;
					range.baseShaderRegister = start;
					range.numDescriptors = end - start;
					range.registerSpace = space;
					range.offsetInDescriptorsFromTableStart = offsetInTable;
					offsetInTable += range.numDescriptors;
					p.ranges.push_back(range);
					if (rangeType == D3D12_SIDECAR_RANGE_SAMPLER)
						out.summary.samplerDescriptors += range.numDescriptors;
					else
						out.summary.cbvSrvUavDescriptors += range.numDescriptors;
				}
				out.parameters.push_back(p);
				++out.summary.descriptorTableCount;
				++out.summary.rootDwords;
			}
			out.summary.rootParameterCount = static_cast<uint32_t>(out.parameters.size());

			if (out.summary.rootDwords > maxRootDwords)
			{
				error = "root DWORD overflow: layout uses " + U64String(out.summary.rootDwords) +
					" DWORDs, budget is " + U64String(maxRootDwords);
				return false;
			}
			if (out.summary.cbvSrvUavDescriptors > maxCsu)
			{
				error = "descriptor limit overflow: CBV/SRV/UAV descriptors " +
					U64String(out.summary.cbvSrvUavDescriptors) + " exceed budget " + U64String(maxCsu);
				return false;
			}
			if (out.summary.samplerDescriptors > maxSamp)
			{
				error = "descriptor limit overflow: sampler descriptors " +
					U64String(out.summary.samplerDescriptors) + " exceed budget " + U64String(maxSamp);
				return false;
			}
			return true;
		}

		bool MergeStagesView(const std::vector<D3D12ShaderStageSidecar> &stages,
			const D3D12RootConstantContract &contract, const D3D12SidecarLimits &limits,
			std::vector<D3D12SidecarResource> &outResources,
			std::vector<D3D12SidecarSamplerPair> &outPairs,
			std::vector<D3D12SidecarSemantic> &outVertexSemantics,
			D3D12RootLayout &outLayout, std::string &error)
		{
			outResources.clear();
			outPairs.clear();
			outVertexSemantics.clear();

			using ResKey = std::tuple<char, uint32_t, uint32_t>;
			std::map<ResKey, size_t> indexByKey;
			for (const auto &stage : stages)
			{
				if (stage.stage == D3D12_SIDECAR_STAGE_VERTEX)
					outVertexSemantics.insert(outVertexSemantics.end(), stage.inputs.begin(), stage.inputs.end());

				for (const auto &r : stage.resources)
				{
					const ResKey key(r.ns, r.space, r.bindPoint);
					auto it = indexByKey.find(key);
					if (it == indexByKey.end())
					{
						indexByKey[key] = outResources.size();
						outResources.push_back(r);
						continue;
					}
					auto &m = outResources[it->second];
					if (m.name != r.name)
					{
						error = "cross-stage binding collision: '" + m.name + "' and '" + r.name +
							"' share ns '" + std::string(1, r.ns) + "' space " + U64String(r.space) +
							" register " + U64String(r.bindPoint);
						return false;
					}
					if (m.inputType != r.inputType || m.bindCount != r.bindCount || m.dimension != r.dimension ||
						m.uFlags != r.uFlags || m.cbvSize != r.cbvSize || m.structureStride != r.structureStride ||
						m.isGlobals != r.isGlobals || m.isRootConstants != r.isRootConstants ||
						m.storageBinding != r.storageBinding || m.returnType != r.returnType ||
						m.numSamples != r.numSamples)
					{
						error = "cross-stage resource disagreement for '" + r.name + "' at " +
							std::string(1, r.ns) + U64String(r.bindPoint) + " space " + U64String(r.space);
						return false;
					}
					if (m.members.size() != r.members.size())
					{
						error = "cross-stage CBV member count disagreement for '" + r.name + "'";
						return false;
					}
					for (size_t i = 0; i < m.members.size(); ++i)
					{
						bool defaultConflict = false;
						if (!SameMember(m.members[i], r.members[i], defaultConflict))
						{
							error = "cross-stage CBV member disagreement for '" + r.name + "' member '" +
								m.members[i].name + "'" + (defaultConflict ? " (conflicting defaults)" : "");
							return false;
						}
						if (m.members[i].defaultBytes.empty() && !r.members[i].defaultBytes.empty())
							m.members[i].defaultBytes = r.members[i].defaultBytes;
					}
					m.comparison = m.comparison || r.comparison;
					m.stageVisibility |= r.stageVisibility;
				}
			}

			std::sort(outResources.begin(), outResources.end(), [](const D3D12SidecarResource &a, const D3D12SidecarResource &b)
			{
				if (a.ns != b.ns) return a.ns < b.ns;
				if (a.space != b.space) return a.space < b.space;
				if (a.bindPoint != b.bindPoint) return a.bindPoint < b.bindPoint;
				return a.name < b.name;
			});

			if (!CheckSameNameSpaceBindings(outResources, error)) return false;
			if (!CheckResourceSet(outResources, limits, error)) return false;

			using PairKey = std::tuple<std::string, uint32_t, uint32_t, std::string, uint32_t, uint32_t,
				bool, std::string, bool, std::string, int32_t, uint32_t>;
			std::map<PairKey, size_t> pairIndex;
			for (const auto &stage : stages)
			{
				for (const auto &p : stage.samplerPairs)
				{
					PairKey key(p.textureName, p.textureRegister, p.textureSpace, p.samplerName,
						p.samplerRegister, p.samplerSpace, p.samplerless, p.pairSource,
						p.hasSourceSamplerFallback, p.sourceSamplerName, p.sourceSamplerRegister,
						p.sourceSamplerSpace);
					auto it = pairIndex.find(key);
					if (it == pairIndex.end())
					{
						pairIndex[key] = outPairs.size();
						outPairs.push_back(p);
					}
					else
					{
						outPairs[it->second].stageVisibility |= p.stageVisibility;
						outPairs[it->second].comparison = outPairs[it->second].comparison || p.comparison;
					}
				}
			}
			std::sort(outPairs.begin(), outPairs.end(), [](const D3D12SidecarSamplerPair &a, const D3D12SidecarSamplerPair &b)
			{
				if (a.textureSpace != b.textureSpace) return a.textureSpace < b.textureSpace;
				if (a.textureRegister != b.textureRegister) return a.textureRegister < b.textureRegister;
				if (a.pairSource != b.pairSource) return a.pairSource < b.pairSource;
				if (a.samplerSpace != b.samplerSpace) return a.samplerSpace < b.samplerSpace;
				if (a.samplerRegister != b.samplerRegister) return a.samplerRegister < b.samplerRegister;
				return a.samplerName < b.samplerName;
			});

			uint32_t allVis = 0;
			for (const auto &s : stages) allVis |= s.stageVisibility;
			if (!ValidateSamplerPairsForResources(outResources, outPairs, allVis, error)) return false;
			if (!BuildRootLayoutFromParts(outResources, contract, limits, allVis, outLayout, error)) return false;
			return true;
		}

		void NormalizeStageRootConstants(std::vector<D3D12ShaderStageSidecar> &stages,
			const D3D12RootConstantContract &contract)
		{
			for (auto &stage : stages)
			{
				for (auto &r : stage.resources) r.isRootConstants = false;
				if (!contract.enabled || !(stage.stageVisibility & contract.stageVisibility)) continue;
				for (auto &r : stage.resources)
					if (r.ns == 'b' && r.bindPoint == contract.bindPoint && r.space == contract.space)
						r.isRootConstants = true;
			}
		}

		bool ValidateContractBackings(const std::vector<D3D12ShaderStageSidecar> &stages,
			const D3D12RootConstantContract &contract, bool requireCovered, std::string &error)
		{
			if (!ValidateContractShape(contract, error)) return false;
			bool coveredAny = false;
			for (const auto &stage : stages)
			{
				for (const auto &r : stage.resources)
				{
					if (!r.isRootConstants) continue;
					if (!contract.enabled || !(stage.stageVisibility & contract.stageVisibility) ||
						r.ns != 'b' || r.bindPoint != contract.bindPoint || r.space != contract.space)
					{
						error = "resource '" + r.name + "' has unexpected isRootConstants flag";
						return false;
					}
				}
				if (!contract.enabled || !(stage.stageVisibility & contract.stageVisibility)) continue;
				coveredAny = true;
				const D3D12SidecarResource *backing = nullptr;
				for (const auto &r : stage.resources)
					if (r.ns == 'b' && r.bindPoint == contract.bindPoint && r.space == contract.space)
						backing = &r;
				if (!backing || !backing->isRootConstants)
				{
					error = "root-constant backing CBV b" + U64String(contract.bindPoint) + " space " +
						U64String(contract.space) + " missing in stage " + U64String(stage.stage);
					return false;
				}
				if (backing->isGlobals)
				{
					error = "root-constant backing CBV '" + backing->name + "' is also a globals CBV";
					return false;
				}
				if (static_cast<uint64_t>(backing->cbvSize) <
					static_cast<uint64_t>(contract.num32BitValues) * 4)
				{
					error = "root-constant backing CBV '" + backing->name + "' size " +
						U64String(backing->cbvSize) + " smaller than num32BitValues*4 (" +
						U64String(static_cast<uint64_t>(contract.num32BitValues) * 4) + ")";
					return false;
				}
			}
			if (contract.enabled && requireCovered && !coveredAny)
			{
				error = "root-constant contract visibility matches none of the sidecar stages";
				return false;
			}
			return true;
		}

		rapidjson::Value ToJson(const D3D12SidecarMember &m, rapidjson::Document::AllocatorType &al)
		{
			rapidjson::Value o(rapidjson::kObjectType);
			auto addStr = [&](const char *k, const std::string &v)
			{
				o.AddMember(rapidjson::Value(k, al), rapidjson::Value(v.c_str(), static_cast<rapidjson::SizeType>(v.size()), al), al);
			};
			addStr("name", m.name);
			addStr("logicalName", m.logicalName);
			o.AddMember("offset", m.offset, al);
			o.AddMember("size", m.size, al);
			o.AddMember("typeClass", m.typeClass, al);
			o.AddMember("type", m.type, al);
			o.AddMember("rows", m.rows, al);
			o.AddMember("columns", m.columns, al);
			o.AddMember("elements", m.elements, al);
			rapidjson::Value bytes(rapidjson::kArrayType);
			for (uint8_t b : m.defaultBytes) bytes.PushBack(static_cast<unsigned int>(b), al);
			o.AddMember("defaultBytes", bytes, al);
			return o;
		}

		rapidjson::Value ToJson(const D3D12SidecarResource &r, rapidjson::Document::AllocatorType &al)
		{
			rapidjson::Value o(rapidjson::kObjectType);
			auto addStr = [&](const char *k, const std::string &v)
			{
				o.AddMember(rapidjson::Value(k, al), rapidjson::Value(v.c_str(), static_cast<rapidjson::SizeType>(v.size()), al), al);
			};
			addStr("name", r.name);
			o.AddMember("inputType", r.inputType, al);
			addStr("ns", std::string(1, r.ns));
			o.AddMember("bindPoint", r.bindPoint, al);
			o.AddMember("bindCount", r.bindCount, al);
			o.AddMember("space", r.space, al);
			o.AddMember("stageVisibility", r.stageVisibility, al);
			o.AddMember("dimension", r.dimension, al);
			o.AddMember("uFlags", r.uFlags, al);
			o.AddMember("returnType", r.returnType, al);
			o.AddMember("numSamples", r.numSamples, al);
			o.AddMember("uID", r.uID, al);
			o.AddMember("comparison", r.comparison, al);
			o.AddMember("isGlobals", r.isGlobals, al);
			o.AddMember("isRootConstants", r.isRootConstants, al);
			o.AddMember("cbvSize", r.cbvSize, al);
			o.AddMember("structureStride", r.structureStride, al);
			o.AddMember("storageBinding", r.storageBinding, al);
			rapidjson::Value members(rapidjson::kArrayType);
			for (const auto &m : r.members) members.PushBack(ToJson(m, al), al);
			o.AddMember("members", members, al);
			return o;
		}

		rapidjson::Value ToJson(const D3D12SidecarSamplerPair &p, rapidjson::Document::AllocatorType &al)
		{
			rapidjson::Value o(rapidjson::kObjectType);
			auto addStr = [&](const char *k, const std::string &v)
			{
				o.AddMember(rapidjson::Value(k, al), rapidjson::Value(v.c_str(), static_cast<rapidjson::SizeType>(v.size()), al), al);
			};
			addStr("textureName", p.textureName);
			o.AddMember("textureRegister", p.textureRegister, al);
			o.AddMember("textureSpace", p.textureSpace, al);
			addStr("samplerName", p.samplerName);
			o.AddMember("samplerRegister", p.samplerRegister, al);
			o.AddMember("samplerSpace", p.samplerSpace, al);
			o.AddMember("stageVisibility", p.stageVisibility, al);
			addStr("pairSource", p.pairSource);
			o.AddMember("samplerless", p.samplerless, al);
			o.AddMember("comparison", p.comparison, al);
			o.AddMember("hasSourceSamplerFallback", p.hasSourceSamplerFallback, al);
			addStr("sourceSamplerName", p.sourceSamplerName);
			o.AddMember("sourceSamplerRegister", p.sourceSamplerRegister, al);
			o.AddMember("sourceSamplerSpace", p.sourceSamplerSpace, al);
			return o;
		}

		rapidjson::Value ToJson(const D3D12SidecarSemantic &s, rapidjson::Document::AllocatorType &al)
		{
			rapidjson::Value o(rapidjson::kObjectType);
			o.AddMember(rapidjson::Value("name", al),
				rapidjson::Value(s.name.c_str(), static_cast<rapidjson::SizeType>(s.name.size()), al), al);
			o.AddMember("index", s.index, al);
			o.AddMember("reg", s.reg, al);
			o.AddMember("mask", s.mask, al);
			o.AddMember("componentType", s.componentType, al);
			o.AddMember("systemValueType", s.systemValueType, al);
			return o;
		}

		rapidjson::Value ToJson(const D3D12ShaderStageSidecar &s, rapidjson::Document::AllocatorType &al)
		{
			rapidjson::Value o(rapidjson::kObjectType);
			auto addStr = [&](const char *k, const std::string &v)
			{
				o.AddMember(rapidjson::Value(k, al), rapidjson::Value(v.c_str(), static_cast<rapidjson::SizeType>(v.size()), al), al);
			};
			o.AddMember("stage", s.stage, al);
			o.AddMember("stageVisibility", s.stageVisibility, al);
			addStr("profile", s.profile);
			addStr("entryPoint", s.entryPoint);
			o.AddMember("shaderVersion", s.shaderVersion, al);
			o.AddMember("minFeatureLevel", s.minFeatureLevel, al);
			o.AddMember("requiredFeatureFlags", s.requiredFeatureFlags, al);
			rapidjson::Value tg(rapidjson::kArrayType);
			for (int i = 0; i < 3; ++i) tg.PushBack(s.threadGroupSize[i], al);
			o.AddMember("threadGroupSize", tg, al);
			rapidjson::Value res(rapidjson::kArrayType);
			for (const auto &r : s.resources) res.PushBack(ToJson(r, al), al);
			o.AddMember("resources", res, al);
			rapidjson::Value pairs(rapidjson::kArrayType);
			for (const auto &p : s.samplerPairs) pairs.PushBack(ToJson(p, al), al);
			o.AddMember("samplerPairs", pairs, al);
			rapidjson::Value ins(rapidjson::kArrayType);
			for (const auto &x : s.inputs) ins.PushBack(ToJson(x, al), al);
			o.AddMember("inputs", ins, al);
			rapidjson::Value outs(rapidjson::kArrayType);
			for (const auto &x : s.outputs) outs.PushBack(ToJson(x, al), al);
			o.AddMember("outputs", outs, al);
			return o;
		}

		bool ReadU32(const rapidjson::Value &o, const char *k, uint32_t &out, std::string &error)
		{
			auto it = o.FindMember(k);
			if (it == o.MemberEnd() || !it->value.IsUint())
			{
				error = std::string("missing or non-uint JSON field '") + k + "'";
				return false;
			}
			out = it->value.GetUint();
			return true;
		}

		bool ReadU64(const rapidjson::Value &o, const char *k, uint64_t &out, std::string &error)
		{
			auto it = o.FindMember(k);
			if (it == o.MemberEnd() || !it->value.IsUint64())
			{
				error = std::string("missing or non-uint64 JSON field '") + k + "'";
				return false;
			}
			out = it->value.GetUint64();
			return true;
		}

		bool ReadI32(const rapidjson::Value &o, const char *k, int32_t &out, std::string &error)
		{
			auto it = o.FindMember(k);
			if (it == o.MemberEnd() || !it->value.IsInt())
			{
				error = std::string("missing or non-int JSON field '") + k + "'";
				return false;
			}
			out = it->value.GetInt();
			return true;
		}

		bool ReadBool(const rapidjson::Value &o, const char *k, bool &out, std::string &error)
		{
			auto it = o.FindMember(k);
			if (it == o.MemberEnd() || !it->value.IsBool())
			{
				error = std::string("missing or non-bool JSON field '") + k + "'";
				return false;
			}
			out = it->value.GetBool();
			return true;
		}

		bool ReadStr(const rapidjson::Value &o, const char *k, std::string &out, std::string &error)
		{
			auto it = o.FindMember(k);
			if (it == o.MemberEnd() || !it->value.IsString())
			{
				error = std::string("missing or non-string JSON field '") + k + "'";
				return false;
			}
			out.assign(it->value.GetString(), it->value.GetStringLength());
			return true;
		}

		const rapidjson::Value *ReadArray(const rapidjson::Value &o, const char *k, std::string &error)
		{
			auto it = o.FindMember(k);
			if (it == o.MemberEnd() || !it->value.IsArray())
			{
				error = std::string("missing or non-array JSON field '") + k + "'";
				return nullptr;
			}
			return &it->value;
		}

		bool FromJson(const rapidjson::Value &v, D3D12SidecarMember &m, std::string &error)
		{
			if (!v.IsObject()) { error = "member JSON entry is not an object"; return false; }
			const rapidjson::Value *bytes = nullptr;
			if (!ReadStr(v, "name", m.name, error) || !ReadStr(v, "logicalName", m.logicalName, error) ||
				!ReadU32(v, "offset", m.offset, error) || !ReadU32(v, "size", m.size, error) ||
				!ReadU32(v, "typeClass", m.typeClass, error) || !ReadU32(v, "type", m.type, error) ||
				!ReadU32(v, "rows", m.rows, error) || !ReadU32(v, "columns", m.columns, error) ||
				!ReadU32(v, "elements", m.elements, error))
				return false;
			bytes = ReadArray(v, "defaultBytes", error);
			if (!bytes) return false;
			m.defaultBytes.clear();
			for (const auto &b : bytes->GetArray())
			{
				if (!b.IsUint() || b.GetUint() > 255)
				{
					error = "member defaultBytes entry out of byte range";
					return false;
				}
				m.defaultBytes.push_back(static_cast<uint8_t>(b.GetUint()));
			}
			return true;
		}

		bool FromJson(const rapidjson::Value &v, D3D12SidecarResource &r, std::string &error)
		{
			if (!v.IsObject()) { error = "resource JSON entry is not an object"; return false; }
			std::string ns;
			if (!ReadStr(v, "name", r.name, error) || !ReadU32(v, "inputType", r.inputType, error) ||
				!ReadStr(v, "ns", ns, error) || !ReadU32(v, "bindPoint", r.bindPoint, error) ||
				!ReadU32(v, "bindCount", r.bindCount, error) || !ReadU32(v, "space", r.space, error) ||
				!ReadU32(v, "stageVisibility", r.stageVisibility, error) ||
				!ReadU32(v, "dimension", r.dimension, error) || !ReadU32(v, "uFlags", r.uFlags, error) ||
				!ReadU32(v, "returnType", r.returnType, error) || !ReadU32(v, "numSamples", r.numSamples, error) ||
				!ReadU32(v, "uID", r.uID, error) || !ReadBool(v, "comparison", r.comparison, error) ||
				!ReadBool(v, "isGlobals", r.isGlobals, error) ||
				!ReadBool(v, "isRootConstants", r.isRootConstants, error) ||
				!ReadU32(v, "cbvSize", r.cbvSize, error) ||
				!ReadU32(v, "structureStride", r.structureStride, error) ||
				!ReadI32(v, "storageBinding", r.storageBinding, error))
				return false;
			if (ns.size() != 1) { error = "resource ns must be a single character"; return false; }
			r.ns = ns[0];
			const rapidjson::Value *members = ReadArray(v, "members", error);
			if (!members) return false;
			r.members.clear();
			for (const auto &mv : members->GetArray())
			{
				D3D12SidecarMember m;
				if (!FromJson(mv, m, error)) return false;
				r.members.push_back(std::move(m));
			}
			return true;
		}

		bool FromJson(const rapidjson::Value &v, D3D12SidecarSamplerPair &p, std::string &error)
		{
			if (!v.IsObject()) { error = "sampler pair JSON entry is not an object"; return false; }
			return ReadStr(v, "textureName", p.textureName, error) &&
				ReadU32(v, "textureRegister", p.textureRegister, error) &&
				ReadU32(v, "textureSpace", p.textureSpace, error) &&
				ReadStr(v, "samplerName", p.samplerName, error) &&
				ReadU32(v, "samplerRegister", p.samplerRegister, error) &&
				ReadU32(v, "samplerSpace", p.samplerSpace, error) &&
				ReadU32(v, "stageVisibility", p.stageVisibility, error) &&
				ReadStr(v, "pairSource", p.pairSource, error) &&
				ReadBool(v, "samplerless", p.samplerless, error) &&
				ReadBool(v, "comparison", p.comparison, error) &&
				ReadBool(v, "hasSourceSamplerFallback", p.hasSourceSamplerFallback, error) &&
				ReadStr(v, "sourceSamplerName", p.sourceSamplerName, error) &&
				ReadI32(v, "sourceSamplerRegister", p.sourceSamplerRegister, error) &&
				ReadU32(v, "sourceSamplerSpace", p.sourceSamplerSpace, error);
		}

		bool FromJson(const rapidjson::Value &v, D3D12SidecarSemantic &s, std::string &error)
		{
			if (!v.IsObject()) { error = "semantic JSON entry is not an object"; return false; }
			return ReadStr(v, "name", s.name, error) && ReadU32(v, "index", s.index, error) &&
				ReadU32(v, "reg", s.reg, error) && ReadU32(v, "mask", s.mask, error) &&
				ReadU32(v, "componentType", s.componentType, error) &&
				ReadU32(v, "systemValueType", s.systemValueType, error);
		}

		template <typename T>
		bool ReadVector(const rapidjson::Value &o, const char *k, std::vector<T> &out, std::string &error)
		{
			const rapidjson::Value *arr = ReadArray(o, k, error);
			if (!arr) return false;
			out.clear();
			for (const auto &item : arr->GetArray())
			{
				T value{};
				if (!FromJson(item, value, error)) return false;
				out.push_back(std::move(value));
			}
			return true;
		}

		bool FromJson(const rapidjson::Value &v, D3D12ShaderStageSidecar &s, std::string &error)
		{
			if (!v.IsObject()) { error = "stage JSON entry is not an object"; return false; }
			if (!ReadU32(v, "stage", s.stage, error) || !ReadU32(v, "stageVisibility", s.stageVisibility, error) ||
				!ReadStr(v, "profile", s.profile, error) || !ReadStr(v, "entryPoint", s.entryPoint, error) ||
				!ReadU32(v, "shaderVersion", s.shaderVersion, error) ||
				!ReadU32(v, "minFeatureLevel", s.minFeatureLevel, error) ||
				!ReadU64(v, "requiredFeatureFlags", s.requiredFeatureFlags, error))
				return false;
			const rapidjson::Value *tg = ReadArray(v, "threadGroupSize", error);
			if (!tg) return false;
			if (tg->Size() != 3) { error = "threadGroupSize must have 3 entries"; return false; }
			for (rapidjson::SizeType i = 0; i < 3; ++i)
			{
				if (!(*tg)[i].IsUint()) { error = "threadGroupSize entries must be uint"; return false; }
				s.threadGroupSize[i] = (*tg)[i].GetUint();
			}
			return ReadVector(v, "resources", s.resources, error) &&
				ReadVector(v, "samplerPairs", s.samplerPairs, error) &&
				ReadVector(v, "inputs", s.inputs, error) &&
				ReadVector(v, "outputs", s.outputs, error);
		}

#if FURY_D3D12_SIDECAR_HAS_DXC
#pragma pack(push, 1)
		struct DxilPartHeader
		{
			uint32_t PartFourCC;
			uint32_t PartSize;
		};

		struct DxilContainerHeader
		{
			uint32_t HeaderFourCC;
			uint8_t HashDigest[16];
			uint16_t VersionMajor;
			uint16_t VersionMinor;
			uint32_t ContainerSizeInBytes;
			uint32_t PartCount;
		};
#pragma pack(pop)

		bool InspectSignedContainer(const uint8_t *bytes, size_t size, bool requireSigned, std::string &error)
		{
			if (!bytes || size < sizeof(DxilContainerHeader) || size > 0x80000000ULL)
			{
				error = "DXIL container pointer/size invalid";
				return false;
			}
			const DxilContainerHeader *hdr = reinterpret_cast<const DxilContainerHeader *>(bytes);
			if (hdr->HeaderFourCC != DXC_FOURCC('D', 'X', 'B', 'C') || hdr->VersionMajor != 1 ||
				hdr->VersionMinor != 0 || hdr->ContainerSizeInBytes != size ||
				hdr->PartCount == 0 || hdr->PartCount > 1024)
			{
				error = "DXIL container header invalid";
				return false;
			}
			const size_t tableBytes = sizeof(DxilContainerHeader) + sizeof(uint32_t) * hdr->PartCount;
			if (tableBytes > size) { error = "DXIL part table exceeds container size"; return false; }
			bool hasDxil = false;
			for (uint32_t i = 0; i < hdr->PartCount; ++i)
			{
				uint32_t off = 0;
				std::memcpy(&off, bytes + sizeof(DxilContainerHeader) + i * 4, 4);
				if (off < tableBytes || static_cast<uint64_t>(off) + sizeof(DxilPartHeader) > size)
				{
					error = "DXIL part offset out of bounds";
					return false;
				}
				DxilPartHeader ph = {};
				std::memcpy(&ph, bytes + off, sizeof(ph));
				if (static_cast<uint64_t>(off) + sizeof(DxilPartHeader) + ph.PartSize > size)
				{
					error = "DXIL part body out of bounds";
					return false;
				}
				if (ph.PartFourCC == DXC_PART_DXIL && ph.PartSize > 0) hasDxil = true;
			}
			if (!hasDxil) { error = "DXIL container has no DXIL part"; return false; }
			if (requireSigned)
			{
				bool allZero = true, allBypass = true;
				for (int i = 0; i < 16; ++i)
				{
					if (hdr->HashDigest[i] != 0x00) allZero = false;
					if (hdr->HashDigest[i] != 0x02) allBypass = false;
				}
				if (allZero || allBypass)
				{
					error = std::string("DXIL container lacks retail signature (hash state ") +
						(allZero ? "zero" : "preview_bypass") + ")";
					return false;
				}
			}
			return true;
		}

		struct RawBind
		{
			std::string name;
			uint32_t type = 0, bindPoint = 0, bindCount = 0, uFlags = 0, space = 0, uID = 0, numSamples = 0;
			uint32_t dim = 0, returnType = 0;
		};

		struct RawMember
		{
			std::string name;
			uint32_t offset = 0, size = 0, typeClass = 0, type = 0, rows = 0, cols = 0, elements = 0, members = 0;
		};

		struct RawCb
		{
			std::string name;
			uint32_t size = 0, bufferType = 0, variables = 0;
			std::vector<RawMember> members;
		};

		struct RawRefl
		{
			uint32_t version = 0, minFeatureLevel = 0, tg[3] = { 0, 0, 0 };
			uint64_t featureFlags = 0;
			std::vector<RawBind> resources;
			std::vector<RawCb> cbs;
			std::vector<D3D12SidecarSemantic> inputs, outputs;
		};

		bool ExtractRawReflection(ID3D12ShaderReflection *r, RawRefl &out, std::string &error)
		{
			if (!r) { error = "null ID3D12ShaderReflection"; return false; }
			D3D12_SHADER_DESC d = {};
			if (FAILED(r->GetDesc(&d))) { error = "ID3D12ShaderReflection::GetDesc failed"; return false; }
			D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
			if (FAILED(r->GetMinFeatureLevel(&level))) { error = "GetMinFeatureLevel failed"; return false; }
			out.minFeatureLevel = static_cast<uint32_t>(level);
			out.version = d.Version;
			out.featureFlags = static_cast<uint64_t>(r->GetRequiresFlags());
			r->GetThreadGroupSize(&out.tg[0], &out.tg[1], &out.tg[2]);

			for (UINT i = 0; i < d.BoundResources; ++i)
			{
				D3D12_SHADER_INPUT_BIND_DESC b = {};
				if (FAILED(r->GetResourceBindingDesc(i, &b)))
				{
					error = "GetResourceBindingDesc failed at index " + U64String(i);
					return false;
				}
				RawBind rb;
				rb.name = b.Name ? b.Name : "";
				rb.type = static_cast<uint32_t>(b.Type);
				rb.bindPoint = b.BindPoint;
				rb.bindCount = b.BindCount;
				rb.uFlags = b.uFlags;
				rb.space = b.Space;
				rb.uID = b.uID;
				rb.numSamples = b.NumSamples;
				rb.dim = static_cast<uint32_t>(b.Dimension);
				rb.returnType = static_cast<uint32_t>(b.ReturnType);
				out.resources.push_back(rb);
			}
			for (UINT i = 0; i < d.ConstantBuffers; ++i)
			{
				ID3D12ShaderReflectionConstantBuffer *cb = r->GetConstantBufferByIndex(i);
				if (!cb) { error = "null constant buffer reflection"; return false; }
				D3D12_SHADER_BUFFER_DESC bd = {};
				if (FAILED(cb->GetDesc(&bd))) { error = "constant buffer GetDesc failed"; return false; }
				RawCb rc;
				rc.name = bd.Name ? bd.Name : "";
				rc.size = bd.Size;
				rc.bufferType = static_cast<uint32_t>(bd.Type);
				rc.variables = bd.Variables;
				for (UINT v = 0; v < bd.Variables; ++v)
				{
					ID3D12ShaderReflectionVariable *var = cb->GetVariableByIndex(v);
					if (!var) { error = "null CBV variable reflection"; return false; }
					D3D12_SHADER_VARIABLE_DESC vd = {};
					if (FAILED(var->GetDesc(&vd))) { error = "CBV variable GetDesc failed"; return false; }
					RawMember m;
					m.name = vd.Name ? vd.Name : "";
					m.offset = vd.StartOffset;
					m.size = vd.Size;
					ID3D12ShaderReflectionType *type = var->GetType();
					D3D12_SHADER_TYPE_DESC td = {};
					if (type && SUCCEEDED(type->GetDesc(&td)))
					{
						m.typeClass = static_cast<uint32_t>(td.Class);
						m.type = static_cast<uint32_t>(td.Type);
						m.rows = td.Rows;
						m.cols = td.Columns;
						m.elements = td.Elements;
						m.members = td.Members;
					}
					rc.members.push_back(m);
				}
				out.cbs.push_back(rc);
			}
			auto readSem = [](ID3D12ShaderReflection *refl, UINT idx, bool input, D3D12SidecarSemantic &s) -> bool
			{
				D3D12_SIGNATURE_PARAMETER_DESC p = {};
				HRESULT hr = input ? refl->GetInputParameterDesc(idx, &p) : refl->GetOutputParameterDesc(idx, &p);
				if (FAILED(hr)) return false;
				s.name = p.SemanticName ? p.SemanticName : "";
				s.index = p.SemanticIndex;
				s.reg = p.Register;
				s.mask = p.Mask;
				s.componentType = static_cast<uint32_t>(p.ComponentType);
				s.systemValueType = static_cast<uint32_t>(p.SystemValueType);
				return true;
			};
			for (UINT i = 0; i < d.InputParameters; ++i)
			{
				D3D12SidecarSemantic s;
				if (!readSem(r, i, true, s)) { error = "GetInputParameterDesc failed"; return false; }
				out.inputs.push_back(s);
			}
			for (UINT i = 0; i < d.OutputParameters; ++i)
			{
				D3D12SidecarSemantic s;
				if (!readSem(r, i, false, s)) { error = "GetOutputParameterDesc failed"; return false; }
				out.outputs.push_back(s);
			}
			return true;
		}

		std::string DumpRawRefl(RawRefl r)
		{
			std::sort(r.resources.begin(), r.resources.end(), [](const RawBind &a, const RawBind &b)
			{
				if (a.type != b.type) return a.type < b.type;
				if (a.space != b.space) return a.space < b.space;
				if (a.bindPoint != b.bindPoint) return a.bindPoint < b.bindPoint;
				return a.name < b.name;
			});
			std::vector<RawCb> cbs = r.cbs;
			std::sort(cbs.begin(), cbs.end(), [](const RawCb &a, const RawCb &b) { return a.name < b.name; });
			auto sortSem = [](std::vector<D3D12SidecarSemantic> &v)
			{
				std::sort(v.begin(), v.end(), [](const D3D12SidecarSemantic &a, const D3D12SidecarSemantic &b)
					{ return a.index != b.index ? a.index < b.index : a.name < b.name; });
			};
			sortSem(r.inputs);
			sortSem(r.outputs);

			std::ostringstream os;
			os << "ver=0x" << std::hex << r.version << std::dec << " min=" << r.minFeatureLevel
				<< " flags=" << r.featureFlags << " tg=" << r.tg[0] << "," << r.tg[1] << "," << r.tg[2] << "\n";
			for (const auto &b : r.resources)
				os << "R " << b.name << " t=" << b.type << " reg=" << b.bindPoint << " n=" << b.bindCount
					<< " sp=" << b.space << " fl=" << b.uFlags << " dim=" << b.dim << " rt=" << b.returnType
					<< " ns=" << b.numSamples << " id=" << b.uID << "\n";
			for (const auto &c : cbs)
			{
				os << "CB " << c.name << " t=" << c.bufferType << " sz=" << c.size << " v=" << c.variables << "\n";
				for (const auto &m : c.members)
					os << "  M " << m.name << " off=" << m.offset << " sz=" << m.size << " cls=" << m.typeClass
						<< " ty=" << m.type << " r=" << m.rows << " c=" << m.cols << " el=" << m.elements
						<< " mb=" << m.members << "\n";
			}
			for (const auto &s : r.inputs)
				os << "IN " << s.name << " i=" << s.index << " reg=" << s.reg << " m=" << s.mask
					<< " ct=" << s.componentType << " sys=" << s.systemValueType << "\n";
			for (const auto &s : r.outputs)
				os << "OUT " << s.name << " i=" << s.index << " reg=" << s.reg << " m=" << s.mask
					<< " ct=" << s.componentType << " sys=" << s.systemValueType << "\n";
			return os.str();
		}

		std::string NarrowDisassemblyBlob(const Microsoft::WRL::ComPtr<IDxcBlobUtf8> &blob)
		{
			if (!blob || !blob->GetStringPointer()) return "";
			return std::string(blob->GetStringPointer(), blob->GetStringLength());
		}

		bool EvalConstInt(const std::string &token, const std::map<std::string, std::string> &defs,
			int depth, std::set<std::string> &visiting, long long &value)
		{
			std::string s = Trim(token);
			if (depth > 64 || s.empty()) return false;
			if (s[0] != '%')
			{
				char *end = nullptr;
				long long v = std::strtoll(s.c_str(), &end, 10);
				if (end == s.c_str() || *end != '\0') return false;
				value = v;
				return true;
			}
			if (!visiting.insert(s).second) return false;
			auto it = defs.find(s);
			if (it == defs.end()) { visiting.erase(s); return false; }
			const std::string &rhs = it->second;
			const size_t sp = rhs.find(' ');
			if (sp == std::string::npos) { visiting.erase(s); return false; }
			const std::string op = rhs.substr(0, sp);
			std::string rest = rhs.substr(sp + 1);
			const size_t i32p = rest.find("i32 ");
			if (i32p != 0) { visiting.erase(s); return false; }
			rest = rest.substr(4);
			if (op == "zext" || op == "trunc" || op == "sext")
			{
				const size_t toPos = rest.find(" to ");
				long long v = 0;
				bool ok = toPos != std::string::npos && EvalConstInt(rest.substr(0, toPos), defs, depth + 1, visiting, v);
				visiting.erase(s);
				if (ok) value = v;
				return ok;
			}
			if (op != "add" && op != "sub" && op != "mul" && op != "or" && op != "and" &&
				op != "xor" && op != "shl" && op != "lshr")
			{
				visiting.erase(s);
				return false;
			}
			const size_t comma = rest.find(',');
			if (comma == std::string::npos) { visiting.erase(s); return false; }
			std::string a = Trim(rest.substr(0, comma));
			std::string b = Trim(rest.substr(comma + 1));
			if (StartsWith(a, "i32 ")) a = Trim(a.substr(4));
			if (StartsWith(b, "i32 ")) b = Trim(b.substr(4));
			long long va = 0, vb = 0;
			bool ok = EvalConstInt(a, defs, depth + 1, visiting, va) &&
				EvalConstInt(b, defs, depth + 1, visiting, vb);
			visiting.erase(s);
			if (!ok) return false;
			if (op == "add") value = va + vb;
			else if (op == "sub") value = va - vb;
			else if (op == "mul") value = va * vb;
			else if (op == "or") value = va | vb;
			else if (op == "and") value = va & vb;
			else if (op == "xor") value = va ^ vb;
			else if (op == "shl") value = (vb >= 0 && vb < 32) ? (va << vb) : 0;
			else value = (vb >= 0 && vb < 32) ? (va >> vb) : 0;
			return true;
		}

		struct HandleDef
		{
			int resClass = -1;
			uint32_t rangeId = 0;
			std::string indexToken;
		};

		const D3D12SidecarResource *ResolveHandleResource(const HandleDef &h, bool isConst, long long reg,
			const std::vector<D3D12SidecarResource> &resources, const char *nsFilter = nullptr)
		{
			char ns = '?';
			switch (h.resClass)
			{
			case 0: ns = 't'; break;
			case 1: ns = 'u'; break;
			case 2: ns = 'b'; break;
			case 3: ns = 's'; break;
			default: return nullptr;
			}
			if (nsFilter && *nsFilter != ns) return nullptr;
			const D3D12SidecarResource *found = nullptr;
			int matches = 0;
			for (const auto &r : resources)
			{
				if (r.ns != ns || r.uID != h.rangeId) continue;
				if (isConst && !(reg >= static_cast<long long>(r.bindPoint) &&
					reg < static_cast<long long>(r.bindPoint) + r.bindCount)) continue;
				found = &r;
				++matches;
			}
			return matches == 1 ? found : nullptr;
		}

		struct TracedPair
		{
			size_t texIndex = 0;
			size_t smpIndex = 0;
			uint32_t count = 0;
			bool comparison = false;
		};

		bool TraceSamplePairs(const std::string &ir, std::vector<D3D12SidecarResource> &resources,
			std::vector<TracedPair> &outPairs, std::string &error)
		{
			std::map<std::string, HandleDef> handles;
			std::map<std::string, std::string> defs;
			std::stringstream lines(ir);
			std::string line;
			while (std::getline(lines, line))
			{
				const size_t eq = line.find(" = ");
				if (eq == std::string::npos) continue;
				const std::string lhs = Trim(line.substr(0, eq));
				const std::string rhs = Trim(line.substr(eq + 3));
				defs[lhs] = rhs;
				if (rhs.find("call ") == std::string::npos) continue;
				const size_t hp = rhs.find("@dx.op.createHandle(");
				if (hp == std::string::npos) continue;
				const size_t open = hp + std::strlen("@dx.op.createHandle(");
				const size_t close = rhs.find(')', open);
				if (close == std::string::npos) continue;
				std::vector<std::string> parts;
				std::stringstream as(rhs.substr(open, close - open));
				std::string part;
				while (std::getline(as, part, ',')) parts.push_back(Trim(part));
				if (parts.size() < 4) continue;
				HandleDef hd;
				const size_t cPos = parts[1].find("i8 ");
				const size_t rPos = parts[2].find("i32 ");
				if (cPos == std::string::npos || rPos == std::string::npos) continue;
				hd.resClass = std::atoi(parts[1].substr(cPos + 3).c_str());
				hd.rangeId = static_cast<uint32_t>(std::strtoul(parts[2].substr(rPos + 4).c_str(), nullptr, 10));
				hd.indexToken = parts[3];
				if (StartsWith(hd.indexToken, "i32 ")) hd.indexToken = Trim(hd.indexToken.substr(4));
				handles[lhs] = hd;
			}

			auto resolveHandle = [&](const std::string &ssa, char expectedNs, size_t &outIndex) -> bool
			{
				auto it = handles.find(ssa);
				if (it == handles.end()) return false;
				std::set<std::string> visiting;
				long long val = 0;
				const bool isConst = EvalConstInt(it->second.indexToken, defs, 0, visiting, val) && val >= 0;
				const char nsBuf[2] = { expectedNs, 0 };
				const D3D12SidecarResource *res = ResolveHandleResource(it->second, isConst, val, resources, nsBuf);
				if (!res) return false;
				outIndex = static_cast<size_t>(res - resources.data());
				return true;
			};

			std::map<std::pair<size_t, size_t>, size_t> pairLookup;
			std::stringstream callLines(ir);
			while (std::getline(callLines, line))
			{
				if (line.find("call ") == std::string::npos || line.find("declare ") != std::string::npos) continue;
				if (line.find("@dx.op.sample") == std::string::npos) continue;
				const bool isCmp = line.find("@dx.op.sampleCmp") != std::string::npos;
				std::vector<std::string> tokens;
				size_t pos = 0;
				const std::string marker = "%dx.types.Handle ";
				while ((pos = line.find(marker, pos)) != std::string::npos)
				{
					size_t start = pos + marker.size(), end = start;
					while (end < line.size() && line[end] != ',' && line[end] != ')' && line[end] != ' ') ++end;
					tokens.push_back(line.substr(start, end - start));
					pos = end;
				}
				if (tokens.size() < 2)
				{
					error = "sample intrinsic call has fewer than 2 handle operands in final DXIL";
					return false;
				}
				size_t texIdx = 0, smpIdx = 0;
				if (!resolveHandle(tokens[0], 't', texIdx) || !resolveHandle(tokens[1], 's', smpIdx))
				{
					error = "unresolved sample handle operands in final DXIL: " + line.substr(0, 160);
					return false;
				}
				auto key = std::make_pair(texIdx, smpIdx);
				auto it = pairLookup.find(key);
				if (it == pairLookup.end())
				{
					TracedPair tp;
					tp.texIndex = texIdx;
					tp.smpIndex = smpIdx;
					tp.count = 1;
					tp.comparison = isCmp;
					pairLookup[key] = outPairs.size();
					outPairs.push_back(tp);
				}
				else
				{
					TracedPair &tp = outPairs[it->second];
					++tp.count;
					tp.comparison = tp.comparison || isCmp;
				}
				if (isCmp) resources[texIdx].comparison = true;
			}
			return true;
		}
#endif // FURY_D3D12_SIDECAR_HAS_DXC
	}

	uint32_t D3D12SidecarShaderVisibility(uint32_t stageVisibilityMask)
	{
		if (stageVisibilityMask == D3D12_SIDECAR_STAGE_VERTEX) return kD3D12SidecarVisVertex;
		if (stageVisibilityMask == D3D12_SIDECAR_STAGE_FRAGMENT) return kD3D12SidecarVisPixel;
		return kD3D12SidecarVisAll;
	}

	D3D12RootConstantContract MakeD3D12IndirectRootConstantContract(
		uint32_t bindPoint, uint32_t space, uint32_t stageVisibility)
	{
		D3D12RootConstantContract c;
		c.enabled = true;
		c.name = "visibleRecordId";
		c.bindPoint = bindPoint;
		c.space = space;
		c.num32BitValues = 1;
		c.stageVisibility = stageVisibility;
		return c;
	}

	bool D3D12RootLayoutSummary::operator==(const D3D12RootLayoutSummary &o) const
	{
		return rootParameterCount == o.rootParameterCount && rootDwords == o.rootDwords &&
			cbvSrvUavDescriptors == o.cbvSrvUavDescriptors &&
			samplerDescriptors == o.samplerDescriptors &&
			descriptorTableCount == o.descriptorTableCount && rootCbvCount == o.rootCbvCount &&
			rootConstantDwords == o.rootConstantDwords;
	}

	bool ValidateD3D12StageSidecar(const D3D12ShaderStageSidecar &stage,
		const D3D12RootConstantContract &rootConstants, std::string &error,
		const D3D12SidecarLimits &limits)
	{
		error.clear();
		if (stage.stage != D3D12_SIDECAR_STAGE_VERTEX && stage.stage != D3D12_SIDECAR_STAGE_FRAGMENT &&
			stage.stage != D3D12_SIDECAR_STAGE_COMPUTE)
		{
			error = "stage sidecar has invalid stage value";
			return false;
		}
		if (stage.stageVisibility != stage.stage)
		{
			error = "stage sidecar stageVisibility does not match stage";
			return false;
		}
		if (stage.entryPoint.empty())
		{
			error = "stage sidecar has empty entryPoint";
			return false;
		}
		uint32_t profStage = 0, shverType = 0, major = 0, minor = 0;
		if (!ParseProfile(stage.profile, profStage, shverType, major, minor) || profStage != stage.stage)
		{
			error = "stage sidecar profile '" + stage.profile + "' does not match stage";
			return false;
		}
		const uint32_t vType = (stage.shaderVersion >> 16) & 0xffff;
		const uint32_t vMajor = (stage.shaderVersion >> 4) & 0xf;
		const uint32_t vMinor = stage.shaderVersion & 0xf;
		if (vType != shverType || vMajor != major || vMinor != minor)
		{
			error = "stage shaderVersion 0x" + [&]() { char b[16]; snprintf(b, sizeof(b), "%x", stage.shaderVersion); return std::string(b); }() +
				" does not match profile " + stage.profile;
			return false;
		}
		if ((stage.requiredFeatureFlags & kFeatureResourceHeapIndexing) != 0 ||
			(stage.requiredFeatureFlags & kFeatureSamplerHeapIndexing) != 0)
		{
			error = "stage requires unsupported bindless descriptor-heap indexing feature flags";
			return false;
		}

		if (!CheckResourceSet(stage.resources, limits, error)) return false;
		if (!CheckSameNameSpaceBindings(stage.resources, error)) return false;
		for (const auto &r : stage.resources)
			if (r.stageVisibility != stage.stageVisibility)
			{
				error = "stage resource '" + r.name + "' stageVisibility does not match owning stage";
				return false;
			}
		if (!ValidateSamplerPairsForResources(stage.resources, stage.samplerPairs, stage.stageVisibility, error))
			return false;
		if (!ValidateContractBackings(std::vector<D3D12ShaderStageSidecar>{ stage }, rootConstants, false, error))
			return false;
		return true;
	}

	bool ValidateD3D12Sidecar(const D3D12ShaderSidecar &sidecar, std::string &error,
		const D3D12SidecarLimits &limits)
	{
		error.clear();
		if (sidecar.version != kD3D12ReflectionSchemaVersion || sidecar.bindingSchema == 0
			|| sidecar.bindingSchema > kD3D12BindingSchemaVersion)
		{
			error = "unsupported sidecar schema/binding version " + U64String(sidecar.version) +
				"/" + U64String(sidecar.bindingSchema);
			return false;
		}
		if (!CheckStageSet(sidecar.stages, error)) return false;
		std::vector<D3D12ShaderStageSidecar> sortedStages = sidecar.stages;
		std::sort(sortedStages.begin(), sortedStages.end(), [](const D3D12ShaderStageSidecar &a, const D3D12ShaderStageSidecar &b)
			{ return a.stage < b.stage; });
		for (const auto &s : sortedStages)
		{
			if (s.stageVisibility != s.stage)
			{
				error = "sidecar stage entry has mismatched stageVisibility";
				return false;
			}
			if (!ValidateD3D12StageSidecar(s, sidecar.rootConstants, error, limits)) return false;
		}
		if (!ValidateContractBackings(sortedStages, sidecar.rootConstants, true, error)) return false;

		std::vector<D3D12SidecarResource> mergedResources;
		std::vector<D3D12SidecarSamplerPair> mergedPairs;
		std::vector<D3D12SidecarSemantic> vertexSemantics;
		D3D12RootLayout layout;
		if (!MergeStagesView(sortedStages, sidecar.rootConstants, limits, mergedResources, mergedPairs,
			vertexSemantics, layout, error))
			return false;

		if (mergedResources.size() != sidecar.resources.size())
		{
			error = "sidecar merged resources count disagrees with stages";
			return false;
		}
		for (size_t i = 0; i < mergedResources.size(); ++i)
			if (!SameResource(mergedResources[i], sidecar.resources[i]))
			{
				error = "sidecar merged resource mismatch at index " + U64String(i);
				return false;
			}
		if (mergedPairs.size() != sidecar.samplerPairs.size())
		{
			error = "sidecar merged sampler pairs count disagrees with stages";
			return false;
		}
		for (size_t i = 0; i < mergedPairs.size(); ++i)
			if (!SamePair(mergedPairs[i], sidecar.samplerPairs[i]))
			{
				error = "sidecar merged sampler pair mismatch at index " + U64String(i);
				return false;
			}
		if (vertexSemantics.size() != sidecar.vertexSemantics.size())
		{
			error = "sidecar vertexSemantics count disagrees with vertex stage inputs";
			return false;
		}
		for (size_t i = 0; i < vertexSemantics.size(); ++i)
			if (!SameSemantic(vertexSemantics[i], sidecar.vertexSemantics[i]))
			{
				error = "sidecar vertexSemantics mismatch at index " + U64String(i);
				return false;
			}
		std::set<std::string> aliasNames;
		for (const auto &alias : sidecar.vertexInputAliases)
		{
			if (alias.first.empty() || !aliasNames.insert(alias.first).second)
			{
				error = "sidecar vertex input alias has an empty or duplicate source name";
				return false;
			}
			const bool found = std::any_of(vertexSemantics.begin(), vertexSemantics.end(),
				[&alias](const D3D12SidecarSemantic &semantic)
				{ return semantic.systemValueType == 0 && semantic.index == alias.second; });
			if (!found)
			{
				error = "sidecar vertex input alias '" + alias.first + "' has no matching final semantic";
				return false;
			}
		}
		if (layout.summary != sidecar.rootLayout)
		{
			error = "sidecar rootLayout summary disagrees with recomputed root layout";
			return false;
		}
		return true;
	}

	bool MergeD3D12StageSidecars(const D3D12SidecarMergeInput &in,
		D3D12ShaderSidecar &out, std::string &error)
	{
		error.clear();
		if (!CheckStageSet(in.stages, error)) return false;
		std::vector<D3D12ShaderStageSidecar> stages = in.stages;
		NormalizeStageRootConstants(stages, in.rootConstants);
		std::sort(stages.begin(), stages.end(), [](const D3D12ShaderStageSidecar &a, const D3D12ShaderStageSidecar &b)
			{ return a.stage < b.stage; });
		for (const auto &s : stages)
		{
			if (s.stageVisibility != s.stage)
			{
				error = "stage sidecar stageVisibility must equal stage bit before merge";
				return false;
			}
			if (!ValidateD3D12StageSidecar(s, in.rootConstants, error, in.limits)) return false;
		}
		if (!ValidateContractBackings(stages, in.rootConstants, true, error)) return false;

		D3D12ShaderSidecar merged;
		merged.version = kD3D12ReflectionSchemaVersion;
		merged.bindingSchema = kD3D12BindingSchemaVersion;
		merged.shaderName = in.shaderName;
		merged.permutation = in.permutation;
		merged.dxcRevision = in.dxcRevision;
		merged.rootConstants = in.rootConstants;
		merged.stages = std::move(stages);

		D3D12RootLayout layout;
		if (!MergeStagesView(merged.stages, merged.rootConstants, in.limits, merged.resources,
			merged.samplerPairs, merged.vertexSemantics, layout, error))
			return false;
		merged.rootLayout = layout.summary;
		out = std::move(merged);
		return true;
	}

	bool BuildD3D12RootLayout(const D3D12ShaderSidecar &sidecar, D3D12RootLayout &out,
		std::string &error, const D3D12SidecarLimits &limits)
	{
		error.clear();
		uint32_t stageVisibility = 0;
		for (const auto &stage : sidecar.stages) stageVisibility |= stage.stageVisibility;
		return BuildRootLayoutFromParts(sidecar.resources, sidecar.rootConstants, limits,
			stageVisibility, out, error);
	}

	bool SeedD3D12ConstantBufferDefaults(const D3D12SidecarResource &cbv,
		std::vector<uint8_t> &shadow, std::string &error)
	{
		error.clear();
		if (cbv.ns != 'b' || cbv.cbvSize == 0)
		{
			error = "SeedD3D12ConstantBufferDefaults requires a valid CBV resource";
			return false;
		}
		const size_t oldSize = shadow.size();
		shadow.resize(cbv.cbvSize, 0);
		(void)oldSize;
		for (const auto &m : cbv.members)
		{
			if (m.size == 0 || static_cast<uint64_t>(m.offset) + m.size > cbv.cbvSize ||
				m.defaultBytes.size() > m.size)
			{
				error = "CBV member '" + m.name + "' has invalid seed range";
				return false;
			}
			if (!m.defaultBytes.empty())
				std::memcpy(shadow.data() + m.offset, m.defaultBytes.data(), m.defaultBytes.size());
		}
		return true;
	}

	std::vector<unsigned char> SerializeD3D12Sidecar(const D3D12ShaderSidecar &sidecar)
	{
		rapidjson::Document doc;
		doc.SetObject();
		auto &al = doc.GetAllocator();
		auto addStr = [&](const char *k, const std::string &v)
		{
			doc.AddMember(rapidjson::Value(k, al),
				rapidjson::Value(v.c_str(), static_cast<rapidjson::SizeType>(v.size()), al), al);
		};
		addStr("format", kSidecarFormat);
		doc.AddMember("version", sidecar.version, al);
		doc.AddMember("bindingSchema", sidecar.bindingSchema, al);
		addStr("shaderName", sidecar.shaderName);
		addStr("permutation", sidecar.permutation);
		addStr("dxcRevision", sidecar.dxcRevision);

		rapidjson::Value rc(rapidjson::kObjectType);
		rc.AddMember("enabled", sidecar.rootConstants.enabled, al);
		rc.AddMember(rapidjson::Value("name", al),
			rapidjson::Value(sidecar.rootConstants.name.c_str(),
				static_cast<rapidjson::SizeType>(sidecar.rootConstants.name.size()), al), al);
		rc.AddMember("bindPoint", sidecar.rootConstants.bindPoint, al);
		rc.AddMember("space", sidecar.rootConstants.space, al);
		rc.AddMember("num32BitValues", sidecar.rootConstants.num32BitValues, al);
		rc.AddMember("stageVisibility", sidecar.rootConstants.stageVisibility, al);
		doc.AddMember("rootConstants", rc, al);

		const D3D12RootLayoutSummary &s = sidecar.rootLayout;
		rapidjson::Value rl(rapidjson::kObjectType);
		rl.AddMember("rootParameterCount", s.rootParameterCount, al);
		rl.AddMember("rootDwords", s.rootDwords, al);
		rl.AddMember("cbvSrvUavDescriptors", s.cbvSrvUavDescriptors, al);
		rl.AddMember("samplerDescriptors", s.samplerDescriptors, al);
		rl.AddMember("descriptorTableCount", s.descriptorTableCount, al);
		rl.AddMember("rootCbvCount", s.rootCbvCount, al);
		rl.AddMember("rootConstantDwords", s.rootConstantDwords, al);
		doc.AddMember("rootLayout", rl, al);

		rapidjson::Value vs(rapidjson::kArrayType);
		for (const auto &x : sidecar.vertexSemantics) vs.PushBack(ToJson(x, al), al);
		doc.AddMember("vertexSemantics", vs, al);
		rapidjson::Value aliases(rapidjson::kArrayType);
		for (const auto &alias : sidecar.vertexInputAliases)
		{
			rapidjson::Value item(rapidjson::kObjectType);
			item.AddMember(rapidjson::Value("name", al), rapidjson::Value(alias.first.c_str(),
				static_cast<rapidjson::SizeType>(alias.first.size()), al), al);
			item.AddMember("location", alias.second, al);
			aliases.PushBack(item, al);
		}
		doc.AddMember("vertexInputAliases", aliases, al);
		rapidjson::Value stages(rapidjson::kArrayType);
		for (const auto &x : sidecar.stages) stages.PushBack(ToJson(x, al), al);
		doc.AddMember("stages", stages, al);
		rapidjson::Value res(rapidjson::kArrayType);
		for (const auto &x : sidecar.resources) res.PushBack(ToJson(x, al), al);
		doc.AddMember("resources", res, al);
		rapidjson::Value pairs(rapidjson::kArrayType);
		for (const auto &x : sidecar.samplerPairs) pairs.PushBack(ToJson(x, al), al);
		doc.AddMember("samplerPairs", pairs, al);

		rapidjson::StringBuffer buffer;
		rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
		doc.Accept(writer);
		const char *text = buffer.GetString();
		return std::vector<unsigned char>(text, text + buffer.GetSize());
	}

	bool DeserializeD3D12Sidecar(const std::vector<unsigned char> &bytes,
		D3D12ShaderSidecar &out, std::string &error)
	{
		error.clear();
		if (bytes.empty() || bytes.size() > kMaxSidecarJsonBytes)
		{
			error = "sidecar JSON size out of bounds";
			return false;
		}
		rapidjson::Document doc;
		doc.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		if (doc.HasParseError() || !doc.IsObject())
		{
			error = std::string("sidecar JSON parse error: ") +
				rapidjson::GetParseError_En(doc.GetParseError());
			return false;
		}
		std::string format;
		if (!ReadStr(doc, "format", format, error)) return false;
		if (format != kSidecarFormat)
		{
			error = "sidecar format string mismatch: '" + format + "'";
			return false;
		}

		D3D12ShaderSidecar sidecar;
		if (!ReadU32(doc, "version", sidecar.version, error) ||
			!ReadU32(doc, "bindingSchema", sidecar.bindingSchema, error) ||
			!ReadStr(doc, "shaderName", sidecar.shaderName, error) ||
			!ReadStr(doc, "permutation", sidecar.permutation, error) ||
			!ReadStr(doc, "dxcRevision", sidecar.dxcRevision, error))
			return false;
		if (sidecar.version != kD3D12ReflectionSchemaVersion || sidecar.bindingSchema == 0
			|| sidecar.bindingSchema > kD3D12BindingSchemaVersion)
		{
			error = "unsupported sidecar schema/binding version " + U64String(sidecar.version) +
				"/" + U64String(sidecar.bindingSchema);
			return false;
		}

		auto rcIt = doc.FindMember("rootConstants");
		if (rcIt == doc.MemberEnd() || !rcIt->value.IsObject())
		{
			error = "sidecar rootConstants object missing";
			return false;
		}
		const rapidjson::Value &rcv = rcIt->value;
		if (!ReadBool(rcv, "enabled", sidecar.rootConstants.enabled, error) ||
			!ReadStr(rcv, "name", sidecar.rootConstants.name, error) ||
			!ReadU32(rcv, "bindPoint", sidecar.rootConstants.bindPoint, error) ||
			!ReadU32(rcv, "space", sidecar.rootConstants.space, error) ||
			!ReadU32(rcv, "num32BitValues", sidecar.rootConstants.num32BitValues, error) ||
			!ReadU32(rcv, "stageVisibility", sidecar.rootConstants.stageVisibility, error))
			return false;

		auto rlIt = doc.FindMember("rootLayout");
		if (rlIt == doc.MemberEnd() || !rlIt->value.IsObject())
		{
			error = "sidecar rootLayout object missing";
			return false;
		}
		const rapidjson::Value &rlv = rlIt->value;
		if (!ReadU32(rlv, "rootParameterCount", sidecar.rootLayout.rootParameterCount, error) ||
			!ReadU32(rlv, "rootDwords", sidecar.rootLayout.rootDwords, error) ||
			!ReadU64(rlv, "cbvSrvUavDescriptors", sidecar.rootLayout.cbvSrvUavDescriptors, error) ||
			!ReadU64(rlv, "samplerDescriptors", sidecar.rootLayout.samplerDescriptors, error) ||
			!ReadU32(rlv, "descriptorTableCount", sidecar.rootLayout.descriptorTableCount, error) ||
			!ReadU32(rlv, "rootCbvCount", sidecar.rootLayout.rootCbvCount, error) ||
			!ReadU32(rlv, "rootConstantDwords", sidecar.rootLayout.rootConstantDwords, error))
			return false;

		if (!ReadVector(doc, "vertexSemantics", sidecar.vertexSemantics, error) ||
			!ReadVector(doc, "stages", sidecar.stages, error) ||
			!ReadVector(doc, "resources", sidecar.resources, error) ||
			!ReadVector(doc, "samplerPairs", sidecar.samplerPairs, error))
			return false;
		auto aliasIt = doc.FindMember("vertexInputAliases");
		if (aliasIt != doc.MemberEnd())
		{
			if (!aliasIt->value.IsArray())
			{
				error = "sidecar vertexInputAliases must be an array";
				return false;
			}
			for (const auto &item : aliasIt->value.GetArray())
			{
				if (!item.IsObject())
				{
					error = "sidecar vertex input alias must be an object";
					return false;
				}
				std::string name;
				uint32_t location = 0;
				if (!ReadStr(item, "name", name, error) || !ReadU32(item, "location", location, error))
					return false;
				sidecar.vertexInputAliases.emplace_back(std::move(name), location);
			}
		}

		if (!ValidateD3D12Sidecar(sidecar, error)) return false;
		out = std::move(sidecar);
		return true;
	}

#if FURY_D3D12_SIDECAR_HAS_DXC
	bool ReflectD3D12StageSidecar(const D3D12StageSidecarInput &in,
		D3D12ShaderStageSidecar &out, std::string &error)
	{
		error.clear();
		using Microsoft::WRL::ComPtr;
		uint32_t expectedStage = 0, expectedShver = 0, profMajor = 0, profMinor = 0;
		if (!ParseProfile(in.profile, expectedStage, expectedShver, profMajor, profMinor) || in.stage != expectedStage)
		{
			error = "D3D12 sidecar input stage/profile mismatch: stage=" + U64String(in.stage) +
				" profile='" + in.profile + "'";
			return false;
		}
		if (in.entryPoint.empty())
		{
			error = "D3D12 sidecar input has empty entryPoint";
			return false;
		}
		if (!InspectSignedContainer(in.dxil, in.dxilSize, in.requireSigned, error)) return false;

		std::map<std::string, std::vector<uint8_t>> defaultsByName;
		for (const auto &d : in.sourceDefaults)
		{
			if (d.name.empty() || !defaultsByName.emplace(d.name, d.bytes).second)
			{
				error = "duplicate or empty source default name '" + d.name + "'";
				return false;
			}
		}

		ComPtr<IDxcUtils> utils;
		HRESULT hr = DxcCreateInstance(CLSID_DxcUtils, __uuidof(IDxcUtils), reinterpret_cast<void **>(utils.GetAddressOf()));
		if (FAILED(hr) || !utils) { error = "DxcCreateInstance(CLSID_DxcUtils) failed"; return false; }

		DxcBuffer buf = { in.dxil, in.dxilSize, DXC_CP_ACP };
		ComPtr<ID3D12ShaderReflection> reflA;
		hr = utils->CreateReflection(&buf, __uuidof(ID3D12ShaderReflection),
			reinterpret_cast<void **>(reflA.GetAddressOf()));
		if (FAILED(hr) || !reflA)
		{
			error = "IDxcUtils::CreateReflection failed on final DXIL container";
			return false;
		}
		RawRefl rawA;
		if (!ExtractRawReflection(reflA.Get(), rawA, error)) return false;

		// Cross-check against IDxcContainerReflection's final DXIL part reflection.
		ComPtr<IDxcBlobEncoding> containerBlob;
		hr = utils->CreateBlob(in.dxil, static_cast<UINT32>(in.dxilSize), DXC_CP_ACP, containerBlob.GetAddressOf());
		if (FAILED(hr) || !containerBlob) { error = "IDxcUtils::CreateBlob failed for container reflection"; return false; }
		ComPtr<IDxcContainerReflection> crefl;
		hr = DxcCreateInstance(CLSID_DxcContainerReflection, __uuidof(IDxcContainerReflection),
			reinterpret_cast<void **>(crefl.GetAddressOf()));
		if (FAILED(hr) || !crefl || FAILED(crefl->Load(containerBlob.Get())))
		{
			error = "IDxcContainerReflection Load failed on final DXIL container";
			return false;
		}
		UINT partIdx = 0;
		UINT partKind = 0;
		if (FAILED(crefl->FindFirstPartKind(DXC_PART_DXIL, &partIdx)) ||
			FAILED(crefl->GetPartKind(partIdx, &partKind)) || partKind != DXC_PART_DXIL)
		{
			error = "IDxcContainerReflection FindFirstPartKind(DXC_PART_DXIL) failed";
			return false;
		}
		ComPtr<ID3D12ShaderReflection> reflB;
		if (FAILED(crefl->GetPartReflection(partIdx, __uuidof(ID3D12ShaderReflection),
			reinterpret_cast<void **>(reflB.GetAddressOf()))) || !reflB)
		{
			error = "IDxcContainerReflection GetPartReflection(ID3D12ShaderReflection) failed";
			return false;
		}
		RawRefl rawB;
		if (!ExtractRawReflection(reflB.Get(), rawB, error)) return false;
		if (DumpRawRefl(rawA) != DumpRawRefl(rawB))
		{
			error = "ID3D12ShaderReflection from CreateReflection and IDxcContainerReflection disagree";
			return false;
		}

		ComPtr<IDxcCompiler3> compiler;
		hr = DxcCreateInstance(CLSID_DxcCompiler, __uuidof(IDxcCompiler3), reinterpret_cast<void **>(compiler.GetAddressOf()));
		if (FAILED(hr) || !compiler) { error = "DxcCreateInstance(CLSID_DxcCompiler) failed for disassembly"; return false; }
		ComPtr<IDxcResult> disRes;
		hr = compiler->Disassemble(&buf, __uuidof(IDxcResult), reinterpret_cast<void **>(disRes.GetAddressOf()));
		HRESULT disStatus = E_FAIL;
		if (disRes) disRes->GetStatus(&disStatus);
		if (FAILED(hr) || !disRes || FAILED(disStatus))
		{
			error = "DXC disassembly of final signed container failed";
			return false;
		}
		ComPtr<IDxcBlobUtf8> disBlob;
		hr = disRes->GetOutput(DXC_OUT_DISASSEMBLY, __uuidof(IDxcBlobUtf8),
			reinterpret_cast<void **>(disBlob.GetAddressOf()), nullptr);
		if (FAILED(hr) || !disBlob) { error = "GetOutput(DXC_OUT_DISASSEMBLY) failed"; return false; }
		const std::string ir = NarrowDisassemblyBlob(disBlob);

		D3D12ShaderStageSidecar stage;
		stage.stage = in.stage;
		stage.stageVisibility = in.stage;
		stage.profile = in.profile;
		stage.entryPoint = in.entryPoint;
		stage.shaderVersion = rawA.version;
		stage.minFeatureLevel = rawA.minFeatureLevel;
		stage.requiredFeatureFlags = rawA.featureFlags;
		for (int i = 0; i < 3; ++i) stage.threadGroupSize[i] = rawA.tg[i];
		stage.inputs = rawA.inputs;
		stage.outputs = rawA.outputs;

		const uint32_t vType = (rawA.version >> 16) & 0xffff;
		const uint32_t vMajor = (rawA.version >> 4) & 0xf;
		const uint32_t vMinor = rawA.version & 0xf;
		if (vType != expectedShver || vMajor != profMajor || vMinor != profMinor)
		{
			error = "final DXIL shaderVersion does not match requested profile " + in.profile;
			return false;
		}
		if ((stage.requiredFeatureFlags & kFeatureResourceHeapIndexing) != 0 ||
			(stage.requiredFeatureFlags & kFeatureSamplerHeapIndexing) != 0)
		{
			error = "shader uses unsupported bindless descriptor-heap indexing (ResourceDescriptorHeap/SamplerDescriptorHeap)";
			return false;
		}

		std::map<std::string, uint32_t> strideByCbName;
		std::map<std::string, const RawCb *> cbBlocksByName;
		for (const auto &rc : rawA.cbs)
		{
			if (rc.bufferType == kCtResourceBindInfo)
			{
				strideByCbName[rc.name] = rc.size;
			}
			else if (rc.bufferType == kCtCBuffer)
			{
				if (cbBlocksByName.count(rc.name)) { error = "duplicate cbuffer block name '" + rc.name + "'"; return false; }
				cbBlocksByName[rc.name] = &rc;
			}
			else
			{
				error = "unsupported resource constant-block type " + U64String(rc.bufferType) + " for '" + rc.name + "' (only cbuffer supported)";
				return false;
			}
		}

		std::set<std::string> cbNamesWithBlocks;
		const std::string logicalPrefix = (in.globals.logicalBlockName.empty() ? "globalParams" : in.globals.logicalBlockName) + "_";
		for (const auto &rb : rawA.resources)
		{
			const char ns = NamespaceForInputType(rb.type);
			if (ns == 0)
			{
				error = "unsupported resource '" + rb.name + "' of D3D_SHADER_INPUT_TYPE " +
					U64String(rb.type) + " (tbuffer/append/consume/counter/acceleration/feedback unsupported)";
				return false;
			}
			D3D12SidecarResource r;
			r.name = rb.name;
			r.inputType = rb.type;
			r.ns = ns;
			r.bindPoint = rb.bindPoint;
			r.bindCount = rb.bindCount;
			r.space = rb.space;
			r.stageVisibility = stage.stageVisibility;
			r.dimension = rb.dim;
			r.uFlags = rb.uFlags;
			r.returnType = rb.returnType;
			r.numSamples = rb.numSamples;
			r.uID = rb.uID;
			r.storageBinding = -1;

			if (r.ns == 'b')
			{
				auto cbIt = cbBlocksByName.find(rb.name);
				if (cbIt == cbBlocksByName.end())
				{
					error = "bound CBV resource '" + rb.name + "' has no D3D_CT_CBUFFER block";
					return false;
				}
				cbNamesWithBlocks.insert(rb.name);
				const RawCb &rc = *cbIt->second;
				r.cbvSize = rc.size;
				for (const auto &rm : rc.members)
				{
					D3D12SidecarMember m;
					m.name = rm.name;
					m.logicalName = StartsWith(rm.name, logicalPrefix) ? rm.name.substr(logicalPrefix.size()) :
						(StartsWith(rm.name, "globalParams_") ? rm.name.substr(std::strlen("globalParams_")) : rm.name);
					m.offset = rm.offset;
					m.size = rm.size;
					m.typeClass = rm.typeClass;
					m.type = rm.type;
					m.rows = rm.rows;
					m.columns = rm.cols;
					m.elements = rm.elements;
					m.defaultBytes = [&]() -> std::vector<uint8_t>
					{
						auto it = defaultsByName.find(m.logicalName);
						if (it != defaultsByName.end()) return it->second;
						it = defaultsByName.find(m.name);
						if (it != defaultsByName.end()) return it->second;
						return {};
					}();
					r.members.push_back(std::move(m));
				}
				if (in.rootConstants.enabled && (stage.stageVisibility & in.rootConstants.stageVisibility) &&
					r.bindPoint == in.rootConstants.bindPoint && r.space == in.rootConstants.space)
					r.isRootConstants = true;
				if (in.globals.present && r.bindPoint == in.globals.bindPoint && r.space == in.globals.space)
				{
					if (!in.globals.hlslBlockName.empty() && r.name != in.globals.hlslBlockName)
					{
						error = "globals CBV name mismatch: reflected '" + r.name + "' expected '" +
							in.globals.hlslBlockName + "'";
						return false;
					}
					r.isGlobals = true;
				}
			}
			else
			{
				r.structureStride = strideByCbName.count(rb.name) ? strideByCbName[rb.name] : 0;
				if (r.ns == 's') r.comparison = (r.uFlags & kSifComparisonSampler) != 0;
				if (IsBufferStorageType(r.inputType))
				{
					r.storageBinding = static_cast<int32_t>(r.bindPoint);
					for (const auto &hint : in.storageHints)
						if (hint.name == r.name && hint.binding >= 0)
							r.storageBinding = hint.binding;
				}
			}
			stage.resources.push_back(std::move(r));
		}

		for (const auto &kv : cbBlocksByName)
			if (!cbNamesWithBlocks.count(kv.first))
			{
				error = "CBV block '" + kv.first + "' is not bound in b namespace";
				return false;
			}

		if (in.globals.present)
		{
			bool foundGlobals = false;
			for (const auto &r : stage.resources) if (r.isGlobals) foundGlobals = true;
			if (!foundGlobals)
			{
				error = "expected globals CBV missing at b" + U64String(in.globals.bindPoint) +
					" space " + U64String(in.globals.space);
				return false;
			}
		}
		if (!ValidateContractBackings(std::vector<D3D12ShaderStageSidecar>{ stage }, in.rootConstants, false, error))
			return false;
		if (in.strictConstantBuffers)
		{
			for (const auto &r : stage.resources)
			{
				if (r.ns != 'b' || r.isGlobals || r.isRootConstants) continue;
				bool allowed = false;
				for (const auto &name : in.allowedExtraCbNames)
					if (name == r.name) allowed = true;
				if (!allowed)
				{
					error = "unexpected constant buffer block '" + r.name + "' at b" +
						U64String(r.bindPoint) + " space " + U64String(r.space);
					return false;
				}
			}
		}
		if (in.enforceStageSpace)
		{
			for (const auto &r : stage.resources)
				if (r.space != in.expectedSpace)
				{
					error = "resource '" + r.name + "' register space " + U64String(r.space) +
						" differs from expected stage space " + U64String(in.expectedSpace);
					return false;
				}
		}

		std::vector<D3D12SidecarResource> workingResources = stage.resources;
		std::vector<TracedPair> traced;
		if (!TraceSamplePairs(ir, workingResources, traced, error)) return false;
		stage.resources = workingResources;

		std::set<std::pair<uint32_t, uint32_t>> texturesWithTracedPair;
		for (const auto &tp : traced)
		{
			const D3D12SidecarResource &tex = stage.resources[tp.texIndex];
			const D3D12SidecarResource &smp = stage.resources[tp.smpIndex];
			texturesWithTracedPair.insert({ tex.space, tex.bindPoint });
			D3D12SidecarSamplerPair p;
			p.textureName = tex.name;
			p.textureRegister = tex.bindPoint;
			p.textureSpace = tex.space;
			p.samplerName = smp.name;
			p.samplerRegister = smp.bindPoint;
			p.samplerSpace = smp.space;
			p.stageVisibility = stage.stageVisibility;
			p.pairSource = "final_dxil";
			p.samplerless = false;
			p.comparison = tp.comparison || smp.comparison;
			stage.samplerPairs.push_back(std::move(p));
		}

		for (const auto &r : stage.resources)
		{
			if (r.ns != 't' || r.inputType != kSitTexture) continue;
			if (texturesWithTracedPair.count({ r.space, r.bindPoint })) continue;

			const D3D12SidecarSamplerHint *hint = nullptr;
			for (const auto &h : in.samplerHints)
				if (h.textureName == r.name) { hint = &h; break; }

			const D3D12SidecarResource *activeSampler = nullptr;
			if (hint)
			{
				if (!hint->samplerName.empty())
					for (const auto &s : stage.resources)
						if (s.ns == 's' && s.name == hint->samplerName) { activeSampler = &s; break; }
				if (!activeSampler && !hint->samplerName.empty())
				{
					const std::string sprivName = "_" + hint->samplerName + "_sampler";
					for (const auto &s : stage.resources)
						if (s.ns == 's' && s.name == sprivName) { activeSampler = &s; break; }
				}
				if (!activeSampler && hint->samplerRegister >= 0)
					for (const auto &s : stage.resources)
						if (s.ns == 's' && s.bindPoint == static_cast<uint32_t>(hint->samplerRegister) &&
							s.space == hint->samplerSpace) { activeSampler = &s; break; }
			}

			D3D12SidecarSamplerPair p;
			p.textureName = r.name;
			p.textureRegister = r.bindPoint;
			p.textureSpace = r.space;
			p.stageVisibility = stage.stageVisibility;
			if (activeSampler)
			{
				p.samplerName = activeSampler->name;
				p.samplerRegister = activeSampler->bindPoint;
				p.samplerSpace = activeSampler->space;
				p.pairSource = "source_hint";
				p.samplerless = false;
				p.comparison = activeSampler->comparison;
			}
			else
			{
				p.pairSource = "samplerless";
				p.samplerless = true;
			}
			if (hint)
			{
				p.hasSourceSamplerFallback = true;
				p.sourceSamplerName = hint->samplerName;
				p.sourceSamplerRegister = hint->samplerRegister;
				p.sourceSamplerSpace = hint->samplerSpace;
			}
			stage.samplerPairs.push_back(std::move(p));
		}

		std::sort(stage.resources.begin(), stage.resources.end(), [](const D3D12SidecarResource &a, const D3D12SidecarResource &b)
		{
			if (a.ns != b.ns) return a.ns < b.ns;
			if (a.space != b.space) return a.space < b.space;
			if (a.bindPoint != b.bindPoint) return a.bindPoint < b.bindPoint;
			return a.name < b.name;
		});
		std::sort(stage.samplerPairs.begin(), stage.samplerPairs.end(), [](const D3D12SidecarSamplerPair &a, const D3D12SidecarSamplerPair &b)
		{
			if (a.textureSpace != b.textureSpace) return a.textureSpace < b.textureSpace;
			if (a.textureRegister != b.textureRegister) return a.textureRegister < b.textureRegister;
			if (a.pairSource != b.pairSource) return a.pairSource < b.pairSource;
			if (a.samplerSpace != b.samplerSpace) return a.samplerSpace < b.samplerSpace;
			if (a.samplerRegister != b.samplerRegister) return a.samplerRegister < b.samplerRegister;
			return a.samplerName < b.samplerName;
		});

		if (!ValidateD3D12StageSidecar(stage, in.rootConstants, error)) return false;
		out = std::move(stage);
		return true;
	}
#else
	bool ReflectD3D12StageSidecar(const D3D12StageSidecarInput &, D3D12ShaderStageSidecar &, std::string &error)
	{
		error = "D3D12 sidecar reflection requires Windows FURY_WITH_DXC host build";
		return false;
	}
#endif
}
