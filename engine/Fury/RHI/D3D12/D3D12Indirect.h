#ifndef _FURY_D3D12_INDIRECT_H_
#define _FURY_D3D12_INDIRECT_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "Fury/RHI/D3D12/D3D12Resources.h"
#include "Fury/RHI/D3D12/D3D12ShaderModules.h"
#include "Fury/RHI/RHIResources.h"
#include "Fury/RHI/RHITypes.h"

namespace fury
{
	class RHID3D12Device;

	struct FURY_API D3D12IndirectStats
	{
		std::uint64_t PrepareCalls = 0;
		std::uint64_t ConversionDispatches = 0;
		std::uint64_t ConvertedRecords = 0;
		std::uint64_t ExecuteCalls = 0;
		std::uint64_t ChunkExecutions = 0;
		std::uint64_t LastChunkCount = 0;
		std::uint32_t LastMaxCommandCount = 0;
		std::uint64_t GpuCountReadbacks = 0;
		std::uint64_t FailureCount = 0;
		std::string LastError;
	};

	class FURY_API D3D12IndirectBatch final : public RHIIndirectBatch
	{
	public:
		explicit D3D12IndirectBatch(const RHIIndirectBatchDesc &desc);
		~D3D12IndirectBatch() override;

		const RHIIndirectBatchDesc &GetDesc() const override { return m_Desc; }

		// Native 24-byte records are internal; read them only for explicit layout diagnostics.
		D3D12BufferRef GetNativeArgumentBuffer() const { return m_NativeArguments; }
		ID3D12Resource *GetNativeArgumentResource() const;
		D3D12BufferRef GetCanonicalArgumentBuffer() const { return m_CanonicalArguments; }
		D3D12BufferRef GetCanonicalCountBuffer() const { return m_CanonicalCounts; }

		ID3D12CommandSignature *GetCommandSignature() const { return m_CommandSignature.Get(); }
		ID3D12RootSignature *GetGraphicsRootSignature() const { return m_GraphicsRootSignature; }
		const D3D12ShaderModuleRef &GetShaderModule() const { return m_ShaderModule; }
		const D3D12RootLayout &GetRootLayout() const { return m_RootLayout; }
		std::int32_t GetRootConstantParameterIndex() const { return m_RootConstantParameterIndex; }

		bool IsPrepared() const { return m_Prepared; }
		std::uint32_t GetChunkCount() const { return m_ChunkCount; }
		std::uint32_t GetChunkCapacity() const { return m_ChunkCapacity; }

		bool ResolveBinding(const std::string &name, char ns, D3D12ResourceBinding &out) const;

	private:
		friend class D3D12IndirectContext;

		RHIIndirectBatchDesc m_Desc;
		RHID3D12Device *m_Device = nullptr;
		D3D12BufferRef m_CanonicalArguments;
		D3D12BufferRef m_CanonicalCounts;
		D3D12BufferRef m_NativeArguments;
		Microsoft::WRL::ComPtr<ID3D12CommandSignature> m_CommandSignature;
		D3D12ShaderModuleRef m_ShaderModule;
		D3D12RootLayout m_RootLayout;
		ID3D12RootSignature *m_GraphicsRootSignature = nullptr;
		ID3D12RootSignature *m_CommandSignatureRoot = nullptr;
		std::int32_t m_RootConstantParameterIndex = -1;
		std::uint32_t m_CommandSignatureRootParam = 0;
		bool m_Prepared = false;
		std::uint32_t m_ChunkCount = 0;
		std::uint32_t m_ChunkCapacity = 0;
	};

	// Command-list hook: caller binds graphics PSO, GetGraphicsRootSignature(), IA state and
	// descriptor tables/constants, then calls Execute. Execute only emits barriers/chunk ExecuteIndirect.
	class FURY_API D3D12IndirectContext final
	{
	public:
		explicit D3D12IndirectContext(RHID3D12Device *device);
		~D3D12IndirectContext();

		D3D12IndirectContext(const D3D12IndirectContext &) = delete;
		D3D12IndirectContext &operator=(const D3D12IndirectContext &) = delete;

		bool Initialize(const std::string &ddcRoot = std::string(), std::string *error = nullptr);
		bool IsReady() const { return m_Ready; }
		bool ValidateComputeStorage(std::string *error = nullptr);

		RHIIndirectBatchRef CreateBatch(const RHIIndirectBatchDesc &desc) const;

		bool Prepare(const RHIIndirectBatchRef &batch,
			ID3D12GraphicsCommandList *commands = nullptr, std::string *error = nullptr);
		bool Execute(const RHIIndirectBatchRef &batch,
			ID3D12GraphicsCommandList *commands = nullptr,
			ID3D12PipelineState *pipelineState = nullptr, std::string *error = nullptr);

		// Copies native 24-byte records; destination must be in COPY_DEST.
		bool CopyNativeArgumentsForDiagnostic(const RHIIndirectBatchRef &batch,
			ID3D12Resource *destination, std::uint64_t destinationOffset = 0,
			std::size_t size = 0, ID3D12GraphicsCommandList *commands = nullptr,
			std::string *error = nullptr);

		// Main applies these to device caps only after its execution probes pass.
		void ApplyCapabilities(RHICapabilities &caps) const;

		const D3D12IndirectStats &GetStats() const { return m_Stats; }
		void ResetStats();

		std::uint32_t GetMaxDrawIndirectCount() const { return m_MaxDrawIndirectCount; }
		void SetMaxDrawIndirectCount(std::uint32_t value) { m_MaxDrawIndirectCount = value > 0 ? value : 1; }

		static constexpr std::uint32_t GetNativeArgumentStride()
		{
			return static_cast<std::uint32_t>(sizeof(std::uint32_t) + sizeof(D3D12_DRAW_INDEXED_ARGUMENTS));
		}

	private:
		bool Fail(const std::string &message, std::string *error);
		bool ValidateLayout(const RHIIndirectBatchDesc &desc, std::uint32_t chunkLimit,
			std::uint32_t &chunkCount, std::string &message) const;
		bool Convert(const D3D12BufferRef &arguments, const D3D12BufferRef &nativeArguments,
			std::uint32_t capacity, std::size_t argumentOffset,
			ID3D12GraphicsCommandList *commands, std::string *error);
		bool EnsureBatchObjects(D3D12IndirectBatch &batch, const D3D12ShaderModuleRef &module,
			std::string &message);
		void RetainForFrame(const RHIIndirectBatchRef &batch) const;

		RHID3D12Device *m_Device = nullptr;
		Microsoft::WRL::ComPtr<ID3D12RootSignature> m_ComputeRootSignature;
		Microsoft::WRL::ComPtr<ID3D12PipelineState> m_ComputePipeline;
		D3D12BufferRef m_ScratchCount;
		bool m_Ready = false;
		std::uint32_t m_MaxDrawIndirectCount = 16384;
		D3D12IndirectStats m_Stats;
	};
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_INDIRECT_H_
