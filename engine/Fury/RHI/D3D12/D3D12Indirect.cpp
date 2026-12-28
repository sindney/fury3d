#include "Fury/RHI/D3D12/D3D12Indirect.h"

#if FURY_RHI_D3D12

#include "Fury/Log.h"
#include "Fury/RenderMetrics.h"
#include "Fury/RHI/D3D12/D3D12DescriptorArena.h"
#include "Fury/RHI/D3D12/D3D12IndirectConversion.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <sstream>
#include <vector>

namespace fury
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		constexpr std::uint32_t kConversionDescriptors = 3;

		struct NativeIndirectRecord
		{
			std::uint32_t visibleRecordId;
			D3D12_DRAW_INDEXED_ARGUMENTS draw;
		};

		static_assert(sizeof(NativeIndirectRecord) == 24, "Native indirect record stride");
		static_assert(offsetof(NativeIndirectRecord, draw) == 4, "Native draw argument offset");
		static_assert(sizeof(RHIIndirectDrawArgs) == 20, "Canonical indirect record stride");

		std::string HrText(HRESULT hr)
		{
			std::ostringstream os;
			os << "0x" << std::hex << static_cast<unsigned int>(hr);
			return os.str();
		}

		D3D12_CPU_DESCRIPTOR_HANDLE OffsetCpu(D3D12_CPU_DESCRIPTOR_HANDLE base,
			std::uint32_t stride, std::uint32_t index)
		{
			base.ptr += static_cast<SIZE_T>(stride) * index;
			return base;
		}

		D3D12_GPU_DESCRIPTOR_HANDLE OffsetGpu(D3D12_GPU_DESCRIPTOR_HANDLE base,
			std::uint32_t stride, std::uint32_t index)
		{
			base.ptr += static_cast<UINT64>(stride) * index;
			return base;
		}

		bool CreateComputeObjects(ID3D12Device *device, const std::vector<unsigned char> &dxil,
			ComPtr<ID3D12RootSignature> &outRootSignature, ComPtr<ID3D12PipelineState> &outPipeline,
			std::string &message)
		{
			D3D12_DESCRIPTOR_RANGE ranges[3] = {};
			ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
			ranges[0].NumDescriptors = 1;
			ranges[0].BaseShaderRegister = 0;
			ranges[0].RegisterSpace = 0;
			ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
			ranges[1].NumDescriptors = 1;
			ranges[1].BaseShaderRegister = 0;
			ranges[1].RegisterSpace = 0;
			ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
			ranges[2].NumDescriptors = 1;
			ranges[2].BaseShaderRegister = 1;
			ranges[2].RegisterSpace = 0;

			D3D12_ROOT_PARAMETER params[4] = {};
			params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
			params[0].Constants.ShaderRegister = 0;
			params[0].Constants.RegisterSpace = 0;
			params[0].Constants.Num32BitValues = 2;
			params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
			for (int i = 0; i < 3; ++i)
			{
				params[i + 1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
				params[i + 1].DescriptorTable.NumDescriptorRanges = 1;
				params[i + 1].DescriptorTable.pDescriptorRanges = &ranges[i];
				params[i + 1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
			}

			D3D12_ROOT_SIGNATURE_DESC rootDesc = {};
			rootDesc.NumParameters = 4;
			rootDesc.pParameters = params;
			rootDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

			ComPtr<ID3DBlob> blob, errors;
			HRESULT hr = D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1_0,
				&blob, &errors);
			if (FAILED(hr) || !blob)
			{
				message = "conversion D3D12SerializeRootSignature failed " + HrText(hr);
				return false;
			}
			ComPtr<ID3D12RootSignature> rootSignature;
			hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
				IID_PPV_ARGS(&rootSignature));
			if (FAILED(hr) || !rootSignature)
			{
				message = "conversion CreateRootSignature failed " + HrText(hr);
				return false;
			}
			rootSignature->SetName(L"Fury.D3D12.IndirectConversionRootSignature");

			D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc = {};
			psoDesc.pRootSignature = rootSignature.Get();
			psoDesc.CS.pShaderBytecode = dxil.data();
			psoDesc.CS.BytecodeLength = dxil.size();
			ComPtr<ID3D12PipelineState> pipeline;
			hr = device->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&pipeline));
			if (FAILED(hr) || !pipeline)
			{
				message = "conversion CreateComputePipelineState failed " + HrText(hr);
				return false;
			}
			pipeline->SetName(L"Fury.D3D12.IndirectConversionPipeline");

			outRootSignature = std::move(rootSignature);
			outPipeline = std::move(pipeline);
			return true;
		}

		bool CreateCommandSignatureFor(ID3D12Device *device, ID3D12RootSignature *rootSignature,
			std::uint32_t rootParamIndex, ComPtr<ID3D12CommandSignature> &out, std::string &message)
		{
			D3D12_INDIRECT_ARGUMENT_DESC args[2] = {};
			args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
			args[0].Constant.RootParameterIndex = rootParamIndex;
			args[0].Constant.DestOffsetIn32BitValues = 0;
			args[0].Constant.Num32BitValuesToSet = 1;
			args[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;

			D3D12_COMMAND_SIGNATURE_DESC sigDesc = {};
			sigDesc.ByteStride = sizeof(NativeIndirectRecord);
			sigDesc.NumArgumentDescs = 2;
			sigDesc.pArgumentDescs = args;
			sigDesc.NodeMask = 0;

			ComPtr<ID3D12CommandSignature> signature;
			const HRESULT hr = device->CreateCommandSignature(&sigDesc, rootSignature,
				IID_PPV_ARGS(&signature));
			if (FAILED(hr) || !signature)
			{
				message = "CreateCommandSignature failed " + HrText(hr);
				return false;
			}
			signature->SetName(L"Fury.D3D12.IndirectCommandSignature");
			out = std::move(signature);
			return true;
		}
	}

	D3D12IndirectBatch::D3D12IndirectBatch(const RHIIndirectBatchDesc &desc) : m_Desc(desc)
	{
	}

	D3D12IndirectBatch::~D3D12IndirectBatch()
	{
		if (m_Device != nullptr)
		{
			if (m_CommandSignature) m_Device->RetireNativeResourceForFrame(m_CommandSignature.Get());
		}
		m_CommandSignature.Reset();
	}

	ID3D12Resource *D3D12IndirectBatch::GetNativeArgumentResource() const
	{
		return m_NativeArguments ? m_NativeArguments->Get() : nullptr;
	}

	bool D3D12IndirectBatch::ResolveBinding(const std::string &name, char ns,
		D3D12ResourceBinding &out) const
	{
		if (!m_ShaderModule) return false;
		const long index = m_ShaderModule->FindResourceIndex(name, ns);
		if (index < 0) return false;
		out = m_ShaderModule->GetResourceBinding(static_cast<size_t>(index));
		return out.rootParameterIndex >= 0;
	}

	D3D12IndirectContext::D3D12IndirectContext(RHID3D12Device *device) : m_Device(device)
	{
	}

	D3D12IndirectContext::~D3D12IndirectContext()
	{
		if (m_Device != nullptr)
		{
			if (m_ComputePipeline) m_Device->RetireNativeResourceForFrame(m_ComputePipeline.Get());
			if (m_ComputeRootSignature) m_Device->RetireNativeResourceForFrame(m_ComputeRootSignature.Get());
		}
		m_ComputePipeline.Reset();
		m_ComputeRootSignature.Reset();
		m_ScratchCount.reset();
	}

	bool D3D12IndirectContext::Fail(const std::string &message, std::string *error)
	{
		++m_Stats.FailureCount;
		m_Stats.LastError = message;
		if (error) *error = message;
		FURYE << "D3D12Indirect: " << message;
		return false;
	}

	void D3D12IndirectContext::ResetStats()
	{
		m_Stats = {};
	}

	bool D3D12IndirectContext::Initialize(const std::string &ddcRoot, std::string *error)
	{
		if (m_Ready) return true;
		if (m_Device == nullptr || m_Device->GetNativeDevice() == nullptr)
			return Fail("device is null or uninitialized", error);
		ID3D12Device *device = m_Device->GetNativeDevice();

		std::vector<unsigned char> dxil;
		bool cacheHit = false;
		std::string loadError;
		if (!LoadD3d12IndirectConversion(dxil, ddcRoot, &cacheHit, loadError) || dxil.empty())
			return Fail("indirect conversion resource load failed: "
				+ (loadError.empty() ? std::string("empty DXIL") : loadError), error);

		std::string message;
		ComPtr<ID3D12RootSignature> rootSignature;
		ComPtr<ID3D12PipelineState> pipeline;
		if (!CreateComputeObjects(device, dxil, rootSignature, pipeline, message))
			return Fail(message, error);

		RHIBufferDesc scratchDesc;
		scratchDesc.Name = "D3D12IndirectConversionScratchCount";
		scratchDesc.Type = RHIBufferType::STORAGE;
		scratchDesc.Size = 16;
		scratchDesc.Stride = 4;
		D3D12BufferRef scratch = D3D12Buffer::Create(m_Device, scratchDesc, nullptr);
		if (!scratch || !scratch->Get())
			return Fail("conversion scratch count allocation failed", error);

		m_ComputeRootSignature = std::move(rootSignature);
		m_ComputePipeline = std::move(pipeline);
		m_ScratchCount = std::move(scratch);
		m_Ready = true;
		if (error) error->clear();
		return true;
	}

	RHIIndirectBatchRef D3D12IndirectContext::CreateBatch(const RHIIndirectBatchDesc &desc) const
	{
		return std::make_shared<D3D12IndirectBatch>(desc);
	}

	bool D3D12IndirectContext::ValidateLayout(const RHIIndirectBatchDesc &desc,
		std::uint32_t chunkLimit, std::uint32_t &chunkCount, std::string &message) const
	{
		chunkCount = 0;
		if (desc.Capacity == 0 || chunkLimit == 0)
		{
			message = "batch Capacity and MaxDrawIndirectCount must be non-zero";
			return false;
		}
		if (desc.Pipeline == nullptr)
		{
			message = "batch Pipeline is required";
			return false;
		}
		if (desc.IndexBuffer == nullptr)
		{
			message = "batch IndexBuffer is required";
			return false;
		}
		if (desc.Arguments == nullptr)
		{
			message = "batch canonical Arguments buffer is required";
			return false;
		}
		if (desc.Counts == nullptr)
		{
			message = "batch Counts buffer is required for GPU-count indirect execution";
			return false;
		}

		auto arguments = std::dynamic_pointer_cast<D3D12Buffer>(desc.Arguments);
		auto counts = std::dynamic_pointer_cast<D3D12Buffer>(desc.Counts);
		if (!arguments || !arguments->Get() || !counts || !counts->Get())
		{
			message = "batch Arguments and Counts must be D3D12Buffer resources";
			return false;
		}

		const std::size_t canonicalStride = sizeof(RHIIndirectDrawArgs);
		if (desc.ArgumentOffset % canonicalStride != 0)
		{
			message = "ArgumentOffset must be aligned to the 20-byte canonical stride";
			return false;
		}
		const std::size_t argCapacity = arguments->GetCapacity();
		if (desc.ArgumentOffset > argCapacity
			|| static_cast<std::uint64_t>(desc.Capacity) > (argCapacity - desc.ArgumentOffset) / canonicalStride)
		{
			message = "canonical argument range [ArgumentOffset, ArgumentOffset + Capacity * 20) exceeds Arguments capacity";
			return false;
		}
		if (desc.ArgumentOffset / canonicalStride > std::numeric_limits<UINT>::max())
		{
			message = "ArgumentOffset exceeds structured SRV FirstElement limit";
			return false;
		}

		if (desc.CountStride < sizeof(std::uint32_t)
			|| desc.CountStride % sizeof(std::uint32_t) != 0
			|| desc.CountOffset % sizeof(std::uint32_t) != 0)
		{
			message = "CountOffset and CountStride must be 4-byte aligned with CountStride >= 4";
			return false;
		}

		chunkCount = desc.Capacity / chunkLimit + (desc.Capacity % chunkLimit != 0 ? 1u : 0u);
		const std::size_t countCapacity = counts->GetCapacity();
		if (desc.CountOffset > countCapacity
			|| static_cast<std::uint64_t>(chunkCount - 1) * desc.CountStride + sizeof(std::uint32_t)
				> static_cast<std::uint64_t>(countCapacity - desc.CountOffset))
		{
			chunkCount = 0;
			message = "count chunks exceed Counts buffer capacity at CountOffset/CountStride";
			return false;
		}
		return true;
	}

	bool D3D12IndirectContext::EnsureBatchObjects(D3D12IndirectBatch &batch,
		const D3D12ShaderModuleRef &module, std::string &message)
	{
		ID3D12Device *device = m_Device->GetNativeDevice();
		const std::uint64_t nativeBytes = static_cast<std::uint64_t>(batch.m_Desc.Capacity)
			* GetNativeArgumentStride();
		if (!batch.m_NativeArguments || batch.m_Prepared || batch.m_NativeArguments->GetCapacity() < nativeBytes)
		{
			RHIBufferDesc nativeDesc;
			nativeDesc.Name = "D3D12IndirectNativeArguments";
			nativeDesc.Type = RHIBufferType::STORAGE;
			nativeDesc.Size = static_cast<std::size_t>(nativeBytes);
			nativeDesc.Stride = GetNativeArgumentStride();
			nativeDesc.UsageFlags = RHI_BUFFER_INDIRECT | RHI_BUFFER_TRANSFER_SRC;
			D3D12BufferRef replacement = D3D12Buffer::Create(m_Device, nativeDesc, nullptr);
			if (!replacement || !replacement->Get())
			{
				message = "native 24-byte indirect argument allocation failed";
				return false;
			}
			if (batch.m_NativeArguments)
				m_Device->RetainResourceForFrame(batch.m_NativeArguments);
			batch.m_NativeArguments = replacement;
		}

		ID3D12RootSignature *rootSignature = module->GetRootSignature();
		const std::int32_t rootParamIndex = module->GetRootConstantParameterIndex();
		if (!batch.m_CommandSignature || batch.m_CommandSignatureRoot != rootSignature
			|| batch.m_CommandSignatureRootParam != static_cast<std::uint32_t>(rootParamIndex))
		{
			ComPtr<ID3D12CommandSignature> signature;
			if (!CreateCommandSignatureFor(device, rootSignature,
				static_cast<std::uint32_t>(rootParamIndex), signature, message))
				return false;
			if (batch.m_CommandSignature)
				m_Device->RetireNativeResourceForFrame(batch.m_CommandSignature.Get());
			batch.m_CommandSignature = std::move(signature);
			batch.m_CommandSignatureRoot = rootSignature;
			batch.m_CommandSignatureRootParam = static_cast<std::uint32_t>(rootParamIndex);
		}

		batch.m_ShaderModule = module;
		batch.m_RootLayout = module->GetRootLayout();
		batch.m_GraphicsRootSignature = rootSignature;
		batch.m_RootConstantParameterIndex = rootParamIndex;
		batch.m_Device = m_Device;
		return true;
	}

	void D3D12IndirectContext::RetainForFrame(const RHIIndirectBatchRef &batch) const
	{
		if (m_Device == nullptr || batch == nullptr) return;
		m_Device->RetainResourceForFrame(batch);
		const RHIIndirectBatchDesc &desc = batch->GetDesc();
		if (desc.Arguments) m_Device->RetainResourceForFrame(desc.Arguments);
		if (desc.Counts) m_Device->RetainResourceForFrame(desc.Counts);
		if (desc.Pipeline) m_Device->RetainResourceForFrame(desc.Pipeline);
		if (desc.IndexBuffer) m_Device->RetainResourceForFrame(desc.IndexBuffer);
		for (const auto &binding : desc.VertexBuffers)
			if (binding.Buffer) m_Device->RetainResourceForFrame(binding.Buffer);
		for (const auto &binding : desc.StorageBuffers)
			if (binding.Buffer) m_Device->RetainResourceForFrame(binding.Buffer);
		for (const auto &binding : desc.Textures)
			if (binding.Texture) m_Device->RetainResourceForFrame(binding.Texture);
		if (m_ScratchCount) m_Device->RetainResourceForFrame(m_ScratchCount);
	}

	bool D3D12IndirectContext::Convert(const D3D12BufferRef &arguments,
		const D3D12BufferRef &nativeArguments, std::uint32_t capacity, std::size_t argumentOffset,
		ID3D12GraphicsCommandList *commands, std::string *error)
	{
		if (arguments == nullptr || nativeArguments == nullptr || commands == nullptr || capacity == 0)
			return Fail("conversion arguments, native records, command list, and capacity are required", error);
		D3D12DescriptorArena *arena = m_Device->GetResourceDescriptorArena();
		if (arena == nullptr)
			return Fail("resource descriptor arena is unavailable", error);
		D3D12DescriptorAllocation allocation = arena->Allocate(kConversionDescriptors);
		ID3D12DescriptorHeap *heap = arena->GetCurrentHeap();
		if (!allocation || heap == nullptr)
			return Fail("resource descriptor arena exhausted for conversion descriptors", error);

		const std::uint32_t stride = m_Device->GetNativeDevice()
			->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
		srv.Format = DXGI_FORMAT_UNKNOWN;
		srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Buffer.NumElements = capacity;
		srv.Buffer.StructureByteStride = static_cast<UINT>(sizeof(RHIIndirectDrawArgs));
		srv.Buffer.FirstElement = static_cast<UINT>(argumentOffset / sizeof(RHIIndirectDrawArgs));
		m_Device->GetNativeDevice()->CreateShaderResourceView(arguments->Get(), &srv,
			OffsetCpu(allocation.Cpu, stride, 0));

		D3D12_UNORDERED_ACCESS_VIEW_DESC uav = {};
		uav.Format = DXGI_FORMAT_UNKNOWN;
		uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
		uav.Buffer.NumElements = capacity;
		uav.Buffer.StructureByteStride = GetNativeArgumentStride();
		m_Device->GetNativeDevice()->CreateUnorderedAccessView(nativeArguments->Get(), nullptr,
			&uav, OffsetCpu(allocation.Cpu, stride, 1));

		uav.Format = DXGI_FORMAT_R32_UINT;
		uav.Buffer.NumElements = 1;
		uav.Buffer.StructureByteStride = 0;
		m_Device->GetNativeDevice()->CreateUnorderedAccessView(m_ScratchCount->Get(), nullptr,
			&uav, OffsetCpu(allocation.Cpu, stride, 2));

		arguments->Transition(commands, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		nativeArguments->Transition(commands, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		m_ScratchCount->Transition(commands, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

		commands->SetDescriptorHeaps(1, &heap);
		commands->SetComputeRootSignature(m_ComputeRootSignature.Get());
		commands->SetPipelineState(m_ComputePipeline.Get());
		const std::uint32_t constants[2] = { capacity, capacity };
		commands->SetComputeRoot32BitConstants(0, 2, constants, 0);
		commands->SetComputeRootDescriptorTable(1, OffsetGpu(allocation.Gpu, stride, 0));
		commands->SetComputeRootDescriptorTable(2, OffsetGpu(allocation.Gpu, stride, 1));
		commands->SetComputeRootDescriptorTable(3, OffsetGpu(allocation.Gpu, stride, 2));
		commands->Dispatch(1, 1, 1);

		D3D12_RESOURCE_BARRIER uavBarriers[2] = {};
		uavBarriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
		uavBarriers[0].UAV.pResource = nativeArguments->Get();
		uavBarriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
		uavBarriers[1].UAV.pResource = m_ScratchCount->Get();
		commands->ResourceBarrier(2, uavBarriers);
		nativeArguments->Transition(commands, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
		return true;
	}

	bool D3D12IndirectContext::ValidateComputeStorage(std::string *error)
	{
		if (!m_Ready) return Fail("conversion context is not initialized for compute validation", error);
		if (m_Device->IsFrameActive())
			return Fail("compute validation requires an inactive frame", error);

		const RHIIndirectDrawArgs canonical[2] = {
			{ 36, 4, 12, -7, 11 },
			{ 60, 2, 24, -3, 42 }
		};
		RHIBufferDesc argumentDesc;
		argumentDesc.Name = "D3D12ComputeProbe.Canonical";
		argumentDesc.Type = RHIBufferType::STORAGE;
		argumentDesc.Size = sizeof(canonical);
		argumentDesc.Stride = sizeof(RHIIndirectDrawArgs);
		auto arguments = D3D12Buffer::Create(m_Device, argumentDesc, canonical);
		RHIBufferDesc nativeDesc;
		nativeDesc.Name = "D3D12ComputeProbe.Native";
		nativeDesc.Type = RHIBufferType::STORAGE;
		nativeDesc.Size = 2 * GetNativeArgumentStride();
		nativeDesc.Stride = GetNativeArgumentStride();
		nativeDesc.UsageFlags = RHI_BUFFER_INDIRECT | RHI_BUFFER_TRANSFER_SRC;
		auto native = D3D12Buffer::Create(m_Device, nativeDesc, nullptr);
		if (arguments == nullptr || native == nullptr)
			return Fail("compute validation buffer allocation failed", error);

		bool converted = false;
		const bool recorded = m_Device->RecordResourceCommands(
			[this, &arguments, &native, &converted, error](ID3D12GraphicsCommandList *commands) {
				converted = Convert(arguments, native, 2, 0, commands, error);
			});
		if (!recorded || !converted)
			return Fail("compute validation dispatch failed", error);

		RHIBufferReadbackRequest request;
		request.Buffer = native;
		request.Size = nativeDesc.Size;
		RHIBufferReadbackResult nativeBytes;
		if (!m_Device->ReadbackBuffer(request, nativeBytes)
			|| nativeBytes.Bytes.size() != 2 * sizeof(NativeIndirectRecord))
			return Fail("compute validation native-record readback failed", error);
		NativeIndirectRecord records[2];
		std::memcpy(records, nativeBytes.Bytes.data(), sizeof(records));
		for (uint32_t i = 0; i < 2; ++i)
		{
			if (records[i].visibleRecordId != canonical[i].firstInstance
				|| records[i].draw.IndexCountPerInstance != canonical[i].indexCount
				|| records[i].draw.InstanceCount != canonical[i].instanceCount
				|| records[i].draw.StartIndexLocation != canonical[i].firstIndex
				|| records[i].draw.BaseVertexLocation != canonical[i].vertexOffset
				|| records[i].draw.StartInstanceLocation != 0)
				return Fail("compute validation native-record mismatch", error);
		}

		request.Buffer = m_ScratchCount;
		request.Size = sizeof(std::uint32_t);
		RHIBufferReadbackResult countBytes;
		std::uint32_t visibleCount = 0;
		if (!m_Device->ReadbackBuffer(request, countBytes)
			|| countBytes.Bytes.size() != sizeof(visibleCount))
			return Fail("compute validation count readback failed", error);
		std::memcpy(&visibleCount, countBytes.Bytes.data(), sizeof(visibleCount));
		if (visibleCount != 2) return Fail("compute validation count mismatch", error);
		if (error) error->clear();
		return true;
	}

	bool D3D12IndirectContext::Prepare(const RHIIndirectBatchRef &ref,
		ID3D12GraphicsCommandList *commands, std::string *error)
	{
		if (!m_Ready || !m_ComputeRootSignature || !m_ComputePipeline || !m_ScratchCount)
			return Fail("conversion context is not initialized", error);
		if (m_Device->HasDeviceFailed())
			return Fail("device has failed before indirect preparation", error);

		auto batch = std::dynamic_pointer_cast<D3D12IndirectBatch>(ref);
		if (!batch)
			return Fail("batch is not a D3D12IndirectBatch", error);

		ID3D12GraphicsCommandList *list = commands ? commands : m_Device->GetNativeCommandList();
		if (!list)
			return Fail("native command list is null; begin a frame or pass an explicit list", error);

		const RHIIndirectBatchDesc &desc = batch->GetDesc();
		std::uint32_t chunkLimit = std::min(desc.Capacity, m_MaxDrawIndirectCount);
		std::uint32_t chunkCount = 0;
		std::string message;
		if (!ValidateLayout(desc, chunkLimit, chunkCount, message))
			return Fail(message, error);

		auto module = std::dynamic_pointer_cast<D3D12ShaderModule>(desc.Pipeline->GetShaders());
		if (!module || !module->IsValid() || !module->GetRootSignature())
			return Fail("batch Pipeline lacks a valid D3D12ShaderModule or root signature", error);
		const std::int32_t rootParamIndex = module->GetRootConstantParameterIndex();
		if (rootParamIndex < 0
			|| static_cast<size_t>(rootParamIndex) >= module->GetRootLayout().parameters.size())
			return Fail("pipeline shader has no visible-record root constant; build graphics variant with CLUSTER_BASE_INSTANCE", error);
		const auto &rootParam = module->GetRootLayout().parameters[static_cast<size_t>(rootParamIndex)];
		if (rootParam.type != D3D12_SIDECAR_ROOT_PARAM_CONSTANTS || rootParam.num32BitValues < 1)
			return Fail("visible-record root parameter is not a 32-bit constant block of at least one value", error);

		if (!EnsureBatchObjects(*batch, module, message))
			return Fail(message, error);

		auto arguments = std::dynamic_pointer_cast<D3D12Buffer>(desc.Arguments);
		batch->m_CanonicalArguments = arguments;
		batch->m_CanonicalCounts = std::dynamic_pointer_cast<D3D12Buffer>(desc.Counts);

		if (!Convert(arguments, batch->m_NativeArguments, desc.Capacity,
			desc.ArgumentOffset, list, error))
			return false;

		batch->m_Prepared = true;
		batch->m_ChunkCapacity = chunkLimit;
		batch->m_ChunkCount = chunkCount;

		RetainForFrame(ref);
		++m_Stats.PrepareCalls;
		++m_Stats.ConversionDispatches;
		m_Stats.ConvertedRecords += desc.Capacity;
		m_Stats.LastError.clear();
		if (error) error->clear();
		return true;
	}

	bool D3D12IndirectContext::Execute(const RHIIndirectBatchRef &ref,
		ID3D12GraphicsCommandList *commands, ID3D12PipelineState *pipelineState, std::string *error)
	{
		if (!m_Ready) return Fail("conversion context is not initialized", error);
		if (m_Device->HasDeviceFailed()) return Fail("device has failed before indirect execution", error);

		auto batch = std::dynamic_pointer_cast<D3D12IndirectBatch>(ref);
		if (!batch) return Fail("batch is not a D3D12IndirectBatch", error);
		if (!batch->m_Prepared || !batch->m_CommandSignature || !batch->m_NativeArguments)
			return Fail("indirect batch is not prepared on this backend", error);

		ID3D12GraphicsCommandList *list = commands ? commands : m_Device->GetNativeCommandList();
		if (!list)
			return Fail("native command list is null; begin a frame or pass an explicit list", error);

		const RHIIndirectBatchDesc &desc = batch->GetDesc();
		std::uint32_t chunkLimit = std::min(desc.Capacity, m_MaxDrawIndirectCount);
		std::uint32_t chunkCount = 0;
		std::string message;
		if (!ValidateLayout(desc, chunkLimit, chunkCount, message))
			return Fail(message, error);

		auto nativeArgs = batch->m_NativeArguments;
		auto counts = std::dynamic_pointer_cast<D3D12Buffer>(desc.Counts);
		if (counts->GetState() == D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
			counts->UavBarrier(list);
		counts->Transition(list, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
		if (nativeArgs->GetState() != D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT)
			nativeArgs->Transition(list, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);

		if (pipelineState != nullptr)
			list->SetPipelineState(pipelineState);

		ID3D12Resource *nativeResource = nativeArgs->Get();
		ID3D12Resource *countResource = counts->Get();
		std::uint32_t maxSeen = 0;
		for (std::uint32_t chunk = 0; chunk < chunkCount; ++chunk)
		{
			const std::uint32_t remaining = desc.Capacity - chunk * chunkLimit;
			const std::uint32_t maxCommandCount = std::min(chunkLimit, remaining);
			const std::uint64_t argumentOffset = static_cast<std::uint64_t>(chunk) * chunkLimit
				* GetNativeArgumentStride();
			const std::uint64_t countOffset = static_cast<std::uint64_t>(desc.CountOffset)
				+ static_cast<std::uint64_t>(chunk) * desc.CountStride;
			list->ExecuteIndirect(batch->m_CommandSignature.Get(), maxCommandCount,
				nativeResource, argumentOffset, countResource, countOffset);
			maxSeen = std::max(maxSeen, maxCommandCount);
		}

		batch->m_ChunkCount = chunkCount;
		batch->m_ChunkCapacity = chunkLimit;
		RetainForFrame(ref);
		++m_Stats.ExecuteCalls;
		m_Stats.ChunkExecutions += chunkCount;
		m_Stats.LastChunkCount = chunkCount;
		m_Stats.LastMaxCommandCount = maxSeen;
		m_Stats.LastError.clear();
		if (error) error->clear();
		RenderMetrics::RecordIndirectDraw();
		return true;
	}

	bool D3D12IndirectContext::CopyNativeArgumentsForDiagnostic(const RHIIndirectBatchRef &ref,
		ID3D12Resource *destination, std::uint64_t destinationOffset, std::size_t size,
		ID3D12GraphicsCommandList *commands, std::string *error)
	{
		if (!m_Ready) return Fail("conversion context is not initialized", error);
		auto batch = std::dynamic_pointer_cast<D3D12IndirectBatch>(ref);
		if (!batch || !batch->m_NativeArguments || !batch->m_NativeArguments->Get())
			return Fail("batch has no native argument buffer to copy", error);
		if (destination == nullptr)
			return Fail("diagnostic destination resource is null", error);

		ID3D12GraphicsCommandList *list = commands ? commands : m_Device->GetNativeCommandList();
		if (!list) return Fail("native command list is null for diagnostic copy", error);

		auto nativeArgs = batch->m_NativeArguments;
		const std::size_t byteSize = size > 0 ? size
			: static_cast<std::size_t>(batch->m_Desc.Capacity) * GetNativeArgumentStride();
		if (byteSize == 0 || byteSize > nativeArgs->GetCapacity())
			return Fail("diagnostic copy size exceeds native argument buffer capacity", error);

		const D3D12_RESOURCE_STATES previousState = nativeArgs->GetState();
		nativeArgs->Transition(list, D3D12_RESOURCE_STATE_COPY_SOURCE);
		list->CopyBufferRegion(destination, static_cast<std::uint64_t>(destinationOffset),
			nativeArgs->Get(), 0, byteSize);
		nativeArgs->Transition(list, previousState);
		RetainForFrame(ref);
		return true;
	}

	void D3D12IndirectContext::ApplyCapabilities(RHICapabilities &caps) const
	{
		caps.SupportsIndirectCount = m_Ready;
		caps.SupportsMultiDrawIndirect = m_Ready;
		caps.SupportsIndirectFirstInstance = m_Ready;
		caps.SupportsShaderDrawID = m_Ready;
		caps.SupportsNativeIndirectBatchEncoding = m_Ready;
		caps.MaxDrawIndirectCount = m_Ready ? m_MaxDrawIndirectCount : 0;
		caps.IndirectArgumentStride = static_cast<std::uint32_t>(sizeof(RHIIndirectDrawArgs));
		caps.IndirectCountOffsetAlignment = static_cast<std::uint32_t>(sizeof(std::uint32_t));
	}
}

#endif // FURY_RHI_D3D12
