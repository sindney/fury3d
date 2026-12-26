#ifndef _FURY_D3D12_SHADER_MODULES_H_
#define _FURY_D3D12_SHADER_MODULES_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Fury/RHI/D3D12/D3D12ShaderReflection.h"
#include "Fury/RHI/RHIResources.h"

namespace fury
{
	class D3D12RootSignatureCache;

	FURY_API std::string MakeD3D12RootLayoutCacheKey(const D3D12RootLayout &layout);

	FURY_API Microsoft::WRL::ComPtr<ID3D12RootSignature> CreateD3D12NativeRootSignature(
		ID3D12Device *device, const D3D12RootLayout &layout, std::string &error);

	class FURY_API D3D12RootSignatureCache
	{
	public:

		Microsoft::WRL::ComPtr<ID3D12RootSignature> GetOrCreate(ID3D12Device *device,
			const D3D12RootLayout &layout, std::string &error);

		size_t GetCachedCount() const;
		void LogStats() const;

		void Clear();

		// Shared cache that stays alive while referenced by modules or callers.
		static std::shared_ptr<D3D12RootSignatureCache> DefaultCache();

	private:

		mutable std::mutex m_Mutex;

		std::map<std::pair<ID3D12Device *, std::string>,
			Microsoft::WRL::ComPtr<ID3D12RootSignature>> m_Cache;
		uint64_t m_HitCount = 0;
		uint64_t m_CreateCount = 0;
		uint64_t m_CreateMicroseconds = 0;
	};

	struct D3D12ShaderModuleReflection
	{
		// Serialized .refl JSON (ShaderModuleCompile::d3d12Reflection or .refl artifact).
		std::vector<unsigned char> sidecarJson;

		// Optional pre-parsed sidecar used when sidecarJson is empty.
		const D3D12ShaderSidecar *sidecar = nullptr;

		// Optional .vert.offscreen.dxil bytes for the offscreen vertex variant.
		std::vector<unsigned char> vertexOffscreenDxil;

		// Optional GLSL variable name -> vertex location aliases (ShaderStageCompile::stageInputs).
		std::vector<std::pair<std::string, int>> vertexInputAliases;

		D3D12SidecarLimits limits = D3D12SidecarLimits();

		// Null uses D3D12RootSignatureCache::DefaultCache().
		std::shared_ptr<D3D12RootSignatureCache> rootSignatureCache;
	};

	struct D3D12ResourceBinding
	{
		uint32_t resourceIndex = 0;

		// Root signature parameter index (-1 when unbound).
		int32_t rootParameterIndex = -1;

		// Index into layout.parameters[rootParameterIndex].ranges (-1 for non-tables).
		int32_t rangeIndex = -1;

		// Offset in descriptors from the start of the bound descriptor table.
		uint32_t descriptorOffset = 0;

		uint32_t descriptorCount = 0;

		bool isRootCbv = false;

		bool isRootConstants = false;
	};

	enum class D3D12UniformKind : unsigned int
	{
		ConstantBufferMember = 0,
		ConstantBuffer = 1,
		Texture = 2,
		Sampler = 3,
		UnorderedAccess = 4,
		RootConstant = 5
	};

	struct D3D12UniformLocation
	{
		// Index into D3D12ShaderSidecar::resources.
		uint32_t resourceIndex = 0;

		// Index into resource members (-1 for whole resource).
		int32_t memberIndex = -1;

		uint32_t offset = 0;

		uint32_t size = 0;

		int32_t rootParameterIndex = -1;

		bool usesRootParameter = false;

		uint32_t descriptorOffset = 0;

		uint32_t descriptorCount = 0;

		uint32_t bindPoint = 0;

		uint32_t space = 0;

		uint32_t stageVisibility = 0;

		uint32_t typeClass = 0;

		uint32_t type = 0;

		uint32_t rows = 0;

		uint32_t columns = 0;

		uint32_t elements = 0;
	};

	struct D3D12UniformInfo
	{
		std::string name;

		D3D12UniformKind kind = D3D12UniformKind::ConstantBufferMember;

		// One entry per backing CBV or resource; select by stage bit via FindLocation.
		std::vector<D3D12UniformLocation> locations;

		const D3D12UniformLocation *FindLocation(uint32_t stageBit) const
		{
			for (const auto &loc : locations)
				if ((loc.stageVisibility & stageBit) != 0)
					return &loc;
			return nullptr;
		}
	};

	// DXIL shader module with merged reflection and cached root signature. Root signature
	// is exposed through GetNativeHandle(); shader bytecode is bound at PSO creation.
	// The owning ID3D12Device must outlive module instances.
	class FURY_API D3D12ShaderModule : public RHIShaderModule
	{
	public:

		D3D12ShaderModule() = default;

		~D3D12ShaderModule() override = default;

		D3D12ShaderModule(const D3D12ShaderModule &) = delete;

		D3D12ShaderModule &operator=(const D3D12ShaderModule &) = delete;

		static std::shared_ptr<D3D12ShaderModule> Create(ID3D12Device *device,
			const std::string &name, const RHIShaderBlob &vertex, const RHIShaderBlob &fragment,
			const RHIShaderBlob &geometry, const D3D12ShaderModuleReflection &reflection = {});

		static std::shared_ptr<D3D12ShaderModule> CreateCompute(ID3D12Device *device,
			const std::string &name, const RHIShaderBlob &compute,
			const D3D12ShaderModuleReflection &reflection = {});

		bool Initialize(ID3D12Device *device, const std::string &name,
			const RHIShaderBlob &vertex, const RHIShaderBlob &fragment,
			const RHIShaderBlob &geometry, const D3D12ShaderModuleReflection &reflection = {});

		bool InitializeCompute(ID3D12Device *device, const std::string &name,
			const RHIShaderBlob &compute, const D3D12ShaderModuleReflection &reflection = {});

		bool IsValid() const override { return m_Valid; }

		RHIUniformHandle ResolveUniform(const std::string &name) override;

		int ResolveAttribLocation(const std::string &name) override;

		bool HasSourceVertexInputAliases() const { return m_HasSourceVertexInputAliases; }

		uintptr_t GetNativeHandle() const override { return reinterpret_cast<uintptr_t>(m_RootSignature.Get()); }

		ID3D12RootSignature *GetRootSignature() const { return m_RootSignature.Get(); }

		const Microsoft::WRL::ComPtr<ID3D12RootSignature> &GetRootSignatureRef() const { return m_RootSignature; }

		const D3D12RootLayout &GetRootLayout() const { return m_RootLayout; }

		const std::string &GetRootLayoutCacheKey() const { return m_RootLayoutCacheKey; }

		const D3D12ShaderSidecar &GetSidecar() const { return m_Sidecar; }

		const std::string &GetName() const { return m_Name; }

		uint64_t GetContentVersion() const { return m_ContentVersion; }

		const std::string &GetError() const { return m_Error; }

		bool IsCompute() const { return m_IsCompute; }

		bool HasOffscreenVertex() const { return !m_VertexOffscreenDxil.empty(); }

		// Empty bytecode when offscreen is requested and no offscreen variant was supplied.
		D3D12_SHADER_BYTECODE GetVertexBytecode(bool offscreen = false) const;

		D3D12_SHADER_BYTECODE GetFragmentBytecode() const;

		D3D12_SHADER_BYTECODE GetComputeBytecode() const;

		const std::vector<unsigned char> &GetVertexDxil(bool offscreen = false) const;

		const std::vector<unsigned char> &GetFragmentDxil() const { return m_FragmentDxil; }

		const std::vector<unsigned char> &GetComputeDxil() const { return m_ComputeDxil; }

		const D3D12ResourceBinding &GetResourceBinding(size_t index) const { return m_ResourceBindings[index]; }

		// First resource with this name (or namespace when ns is 'b'/'t'/'u'/'s'), -1 when absent.
		long FindResourceIndex(const std::string &name, char ns = 0) const;

		const D3D12SidecarResource *FindGlobalsCbv(uint32_t stageBit) const;

		int32_t GetRootConstantParameterIndex() const { return m_RootConstantParameterIndex; }

		size_t GetUniformCount() const { return m_Uniforms.size(); }

		const D3D12UniformInfo *GetUniformInfo(RHIUniformHandle handle) const;

	private:

		bool InitializeInternal(ID3D12Device *device, const std::string &name,
			const D3D12ShaderModuleReflection &reflection);

		bool BuildResourceBindingsAndUniforms(std::string &error);

		bool RegisterUniform(const D3D12UniformInfo &info,
			const std::vector<std::string> &aliases);

		std::string m_Name;

		uint64_t m_ContentVersion = 0;

		std::string m_Error;

		bool m_Valid = false;

		bool m_IsCompute = false;

		std::vector<unsigned char> m_VertexDxil;

		std::vector<unsigned char> m_VertexOffscreenDxil;

		std::vector<unsigned char> m_FragmentDxil;

		std::vector<unsigned char> m_ComputeDxil;

		D3D12ShaderSidecar m_Sidecar;

		D3D12RootLayout m_RootLayout;

		std::string m_RootLayoutCacheKey;

		Microsoft::WRL::ComPtr<ID3D12RootSignature> m_RootSignature;

		std::shared_ptr<D3D12RootSignatureCache> m_RootSignatureCache;

		std::vector<D3D12ResourceBinding> m_ResourceBindings;

		int32_t m_RootConstantParameterIndex = -1;

		std::vector<D3D12UniformInfo> m_Uniforms;

		std::unordered_map<std::string, RHIUniformHandle> m_UniformIndex;

		std::unordered_map<std::string, int> m_AttribLocations;

		bool m_HasSourceVertexInputAliases = false;
	};

	using D3D12ShaderModuleRef = std::shared_ptr<D3D12ShaderModule>;
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_SHADER_MODULES_H_
