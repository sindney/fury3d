#ifndef _FURY_RHI_D3D12_SHADER_REFLECTION_H_
#define _FURY_RHI_D3D12_SHADER_REFLECTION_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Fury/Macros.h"

namespace fury
{
	// Stage kind values double as stage-visibility bitmask bits.
	enum D3D12SidecarStage
	{
		D3D12_SIDECAR_STAGE_VERTEX = 1,
		D3D12_SIDECAR_STAGE_FRAGMENT = 2,
		D3D12_SIDECAR_STAGE_COMPUTE = 4
	};

	// Schema values; map explicitly to D3D12_ROOT_PARAMETER_TYPE_*.
	enum D3D12SidecarRootParamType
	{
		D3D12_SIDECAR_ROOT_PARAM_TABLE = 0,
		D3D12_SIDECAR_ROOT_PARAM_CONSTANTS = 1,
		D3D12_SIDECAR_ROOT_PARAM_CBV = 2
	};

	// Schema values; map explicitly to D3D12_DESCRIPTOR_RANGE_TYPE_*.
	enum D3D12SidecarRangeType
	{
		D3D12_SIDECAR_RANGE_SRV = 0,
		D3D12_SIDECAR_RANGE_UAV = 1,
		D3D12_SIDECAR_RANGE_CBV = 2,
		D3D12_SIDECAR_RANGE_SAMPLER = 3
	};

	// Root visibility values match D3D12_SHADER_VISIBILITY_ALL / VERTEX / PIXEL.
	constexpr uint32_t kD3D12SidecarVisAll = 0;
	constexpr uint32_t kD3D12SidecarVisVertex = 1;
	constexpr uint32_t kD3D12SidecarVisPixel = 5;

	constexpr uint32_t kD3D12ReflectionSchemaVersion = 1;
	constexpr uint32_t kD3D12BindingSchemaVersion = 13;


	struct D3D12SidecarLimits
	{
		uint32_t maxRootDwords = 64;
		uint64_t maxCbvSrvUavDescriptors = 1000000;
		uint64_t maxSamplerDescriptors = 2048;
		uint64_t maxCbvSize = 65536;
	};

	struct D3D12SidecarSourceDefault
	{
		std::string name;
		std::vector<uint8_t> bytes;
	};

	struct D3D12SidecarExpectedGlobals
	{
		bool present = false;
		uint32_t bindPoint = 0;
		uint32_t space = 0;
		std::string hlslBlockName;
		std::string logicalBlockName = "globalParams";
	};

	struct D3D12SidecarSamplerHint
	{
		std::string textureName;
		std::string samplerName;
		int32_t samplerRegister = -1;
		uint32_t samplerSpace = 0;
	};

	struct D3D12SidecarStorageHint
	{
		std::string name;
		int32_t binding = -1;
	};

	struct D3D12RootConstantContract
	{
		bool enabled = false;
		std::string name;
		uint32_t bindPoint = 0;
		uint32_t space = 0;
		uint32_t num32BitValues = 1;
		uint32_t stageVisibility = 0;
	};

	struct D3D12SidecarMember
	{
		std::string name;
		std::string logicalName;
		uint32_t offset = 0;
		uint32_t size = 0;
		uint32_t typeClass = 0;
		uint32_t type = 0;
		uint32_t rows = 0;
		uint32_t columns = 0;
		uint32_t elements = 0;
		std::vector<uint8_t> defaultBytes;
	};

	struct D3D12SidecarResource
	{
		std::string name;
		uint32_t inputType = 0;
		char ns = '?';
		uint32_t bindPoint = 0;
		uint32_t bindCount = 0;
		uint32_t space = 0;
		uint32_t stageVisibility = 0;
		uint32_t dimension = 0;
		uint32_t uFlags = 0;
		uint32_t returnType = 0;
		uint32_t numSamples = 0;
		uint32_t uID = 0;
		bool comparison = false;
		bool isGlobals = false;
		bool isRootConstants = false;
		uint32_t cbvSize = 0;
		uint32_t structureStride = 0;
		int32_t storageBinding = -1;
		std::vector<D3D12SidecarMember> members;
	};

	struct D3D12SidecarSamplerPair
	{
		std::string textureName;
		uint32_t textureRegister = 0;
		uint32_t textureSpace = 0;
		std::string samplerName;
		uint32_t samplerRegister = 0;
		uint32_t samplerSpace = 0;
		uint32_t stageVisibility = 0;
		std::string pairSource;
		bool samplerless = false;
		bool comparison = false;
		bool hasSourceSamplerFallback = false;
		std::string sourceSamplerName;
		int32_t sourceSamplerRegister = -1;
		uint32_t sourceSamplerSpace = 0;
	};

	struct D3D12SidecarSemantic
	{
		std::string name;
		uint32_t index = 0;
		uint32_t reg = 0;
		uint32_t mask = 0;
		uint32_t componentType = 0;
		uint32_t systemValueType = 0;
	};

	struct D3D12ShaderStageSidecar
	{
		uint32_t stage = 0;
		uint32_t stageVisibility = 0;
		std::string profile;
		std::string entryPoint;
		uint32_t shaderVersion = 0;
		uint32_t minFeatureLevel = 0;
		uint64_t requiredFeatureFlags = 0;
		uint32_t threadGroupSize[3] = { 0, 0, 0 };
		std::vector<D3D12SidecarResource> resources;
		std::vector<D3D12SidecarSamplerPair> samplerPairs;
		std::vector<D3D12SidecarSemantic> inputs;
		std::vector<D3D12SidecarSemantic> outputs;
	};

	struct D3D12RootLayoutRange
	{
		uint32_t rangeType = 0;
		uint32_t numDescriptors = 0;
		uint32_t baseShaderRegister = 0;
		uint32_t registerSpace = 0;
		uint32_t offsetInDescriptorsFromTableStart = 0;
	};

	struct D3D12RootLayoutParameter
	{
		uint32_t type = 0;
		uint32_t shaderVisibility = 0;
		uint32_t shaderRegister = 0;
		uint32_t registerSpace = 0;
		uint32_t num32BitValues = 0;
		std::vector<D3D12RootLayoutRange> ranges;
	};

	struct D3D12RootLayoutSummary
	{
		uint32_t rootParameterCount = 0;
		uint32_t rootDwords = 0;
		uint64_t cbvSrvUavDescriptors = 0;
		uint64_t samplerDescriptors = 0;
		uint32_t descriptorTableCount = 0;
		uint32_t rootCbvCount = 0;
		uint32_t rootConstantDwords = 0;

		bool operator==(const D3D12RootLayoutSummary &o) const;
		bool operator!=(const D3D12RootLayoutSummary &o) const { return !(*this == o); }
	};

	struct D3D12RootLayout
	{
		uint32_t rootSignatureFlags = 0;
		D3D12RootLayoutSummary summary;
		std::vector<D3D12RootLayoutParameter> parameters;
	};

	struct D3D12ShaderSidecar
	{
		uint32_t version = kD3D12ReflectionSchemaVersion;
		uint32_t bindingSchema = kD3D12BindingSchemaVersion;
		std::string shaderName;
		std::string permutation;
		std::string dxcRevision;
		D3D12RootConstantContract rootConstants;
		std::vector<D3D12ShaderStageSidecar> stages;
		std::vector<D3D12SidecarResource> resources;
		std::vector<D3D12SidecarSamplerPair> samplerPairs;
		std::vector<D3D12SidecarSemantic> vertexSemantics;
		std::vector<std::pair<std::string, uint32_t>> vertexInputAliases;
		D3D12RootLayoutSummary rootLayout;
	};

	struct D3D12StageSidecarInput
	{
		const uint8_t *dxil = nullptr;
		size_t dxilSize = 0;
		uint32_t stage = 0;
		std::string profile;
		std::string entryPoint;
		uint32_t expectedSpace = 0;
		// Reject any active resource whose space differs from expectedSpace when true.
		bool enforceStageSpace = false;
		// Reject zero/preview-bypass hash digests when true (retail signing via external dxil.dll validator).
		bool requireSigned = true;
		// Reject CBVs other than isGlobals, isRootConstants, or listed in allowedExtraCbNames.
		bool strictConstantBuffers = false;
		D3D12SidecarExpectedGlobals globals;
		D3D12RootConstantContract rootConstants;
		std::vector<std::string> allowedExtraCbNames;
		std::vector<D3D12SidecarSourceDefault> sourceDefaults;
		std::vector<D3D12SidecarSamplerHint> samplerHints;
		std::vector<D3D12SidecarStorageHint> storageHints;
	};

	struct D3D12SidecarMergeInput
	{
		std::string shaderName;
		std::string permutation;
		std::string dxcRevision;
		D3D12RootConstantContract rootConstants;
		std::vector<D3D12ShaderStageSidecar> stages;
		D3D12SidecarLimits limits;
	};

	FURY_API uint32_t D3D12SidecarShaderVisibility(uint32_t stageVisibilityMask);

	// Dedicated 1-DWORD per-draw visible-record root constant contract (D5/D10).
	FURY_API D3D12RootConstantContract MakeD3D12IndirectRootConstantContract(
		uint32_t bindPoint, uint32_t space, uint32_t stageVisibility);

	// Host-only final signed DXIL reflection. Returns false when built without FURY_WITH_DXC.
	FURY_API bool ReflectD3D12StageSidecar(const D3D12StageSidecarInput &in,
		D3D12ShaderStageSidecar &out, std::string &error);

	// Pure sidecar checks and merge (no DXC dependency; usable by packaged runtimes).
	FURY_API bool ValidateD3D12StageSidecar(const D3D12ShaderStageSidecar &stage,
		const D3D12RootConstantContract &rootConstants, std::string &error,
		const D3D12SidecarLimits &limits = D3D12SidecarLimits());

	FURY_API bool MergeD3D12StageSidecars(const D3D12SidecarMergeInput &in,
		D3D12ShaderSidecar &out, std::string &error);

	FURY_API bool BuildD3D12RootLayout(const D3D12ShaderSidecar &sidecar, D3D12RootLayout &out,
		std::string &error, const D3D12SidecarLimits &limits = D3D12SidecarLimits());

	FURY_API bool ValidateD3D12Sidecar(const D3D12ShaderSidecar &sidecar, std::string &error,
		const D3D12SidecarLimits &limits = D3D12SidecarLimits());

	// Seeds non-empty member defaultBytes into shadow (resized to cbv.cbvSize, existing bytes kept).
	FURY_API bool SeedD3D12ConstantBufferDefaults(const D3D12SidecarResource &cbv,
		std::vector<uint8_t> &shadow, std::string &error);

	FURY_API std::vector<unsigned char> SerializeD3D12Sidecar(const D3D12ShaderSidecar &sidecar);

	// Parses schema version 1 JSON and runs ValidateD3D12Sidecar with hardware default limits.
	FURY_API bool DeserializeD3D12Sidecar(const std::vector<unsigned char> &bytes,
		D3D12ShaderSidecar &out, std::string &error);
}

#endif // _FURY_RHI_D3D12_SHADER_REFLECTION_H_
