#ifndef _FURY_RHI_D3D12_COMMAND_LIST_H_
#define _FURY_RHI_D3D12_COMMAND_LIST_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

#include "Fury/RHI/D3D12/D3D12Pipelines.h"
#include "Fury/RHI/D3D12/D3D12RenderTargets.h"
#include "Fury/RHI/D3D12/D3D12Resources.h"
#include "Fury/RHI/D3D12/D3D12UniformState.h"
#include "Fury/RHI/RHICommandList.h"

namespace fury
{
	class RHID3D12Device;

	class FURY_API D3D12CommandList : public RHICommandList
	{
	public:
		static const unsigned int MAX_VERTEX_STREAMS = D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;
		static const unsigned int MESH_STREAM_BASE = 16;
		static const unsigned int INSTANCE_STREAM = 24;
		static const unsigned int CONSTANTS_STREAM = 25;

		explicit D3D12CommandList(RHID3D12Device *device);
		~D3D12CommandList() override;

		D3D12CommandList(const D3D12CommandList &) = delete;
		D3D12CommandList &operator=(const D3D12CommandList &) = delete;

		void OnBeginFrame();
		void OnEndFrame();
		void InvalidateGraphicsBindings();
		void OnNativeCommandListReset();

		void BeginRenderTargets(const RHIRenderTargetSetRef &targets, ClearMode clear, const Color &clearColor) override;
		void BeginBackbuffer(int width, int height, ClearMode clear, const Color &clearColor) override;
		void EndRenderTargets() override;

		bool HasDepthAttachment() const override;
		void SetViewport(int x, int y, int width, int height) override;
		void SetScissor(bool enabled, int x, int y, int width, int height) override;
		void Clear(ClearMode mode, const Color &color) override;
		void ClearColorUInt(unsigned int value) override;
		void SetPipeline(const RHIGraphicsPipelineRef &pipeline) override;
		void BindShaderModule(const RHIShaderModuleRef &module) override;
		void SetRasterState(BlendMode blend, CompareMode depthFunc, bool depthTest, bool depthWrite, CullMode cull) override;
		void SetBlendMode(BlendMode mode) override;
		void SetDepthState(CompareMode func, bool test, bool write) override;
		void SetCullMode(CullMode mode) override;
		void SetColorWriteEnabled(bool enabled) override;
		void SetBlendEnabled(unsigned int attachment, bool enabled) override;
		void SetSRGBWriteEnabled(bool enabled) override;
		void PushRenderTarget() override;
		void PopRenderTarget() override;
		void SetPrimitiveMode(RHIPrimitiveMode mode) override;
		void SetFillMode(RHIFillMode mode) override;
		void SetDepthBias(float factor, float units) override;
		void SetVertexBuffer(const RHIBufferRef &buffer, unsigned int stream = 0) override;
		void SetIndexBuffer(const RHIBufferRef &buffer) override;
		void SetMeshGeometry(const RHIMeshGeometryDesc &desc) override;
		void SetInstanceMatrixStream(const RHIBufferRef &buffer, const char *const attrNames[4]) override;
		void SetStorageBuffer(unsigned int binding, const RHIBufferRef &buffer) override;
		void SetStorageBufferNamed(const char *name, unsigned int binding, const RHIBufferRef &buffer) override;
		void ClearStorageBuffer(const RHIBufferRef &buffer, std::uint32_t value = 0) override;
		RHIUniformHandle ResolveUniform(const std::string &name) override;
		void SetUniformFloat(const std::string &name, float v0) override;
		void SetUniformFloat(const std::string &name, float v0, float v1) override;
		void SetUniformFloat(const std::string &name, float v0, float v1, float v2) override;
		void SetUniformFloat(const std::string &name, float v0, float v1, float v2, float v3) override;
		void SetUniformFloatArray(const std::string &name, int size, int count, const float *value) override;
		void SetUniformInt(const std::string &name, int v0) override;
		void SetUniformInt(const std::string &name, int v0, int v1) override;
		void SetUniformInt(const std::string &name, int v0, int v1, int v2) override;
		void SetUniformInt(const std::string &name, int v0, int v1, int v2, int v3) override;
		void SetUniformIntArray(const std::string &name, int size, int count, const int *value) override;
		void SetUniformUInt(const std::string &name, unsigned int v0) override;
		void SetUniformMatrix(const std::string &name, const Matrix4 &matrix) override;
		void SetUniformMatrix(const std::string &name, const float *raw) override;
		void SetUniformMatrices(const std::string &name, int count, const float *raw) override;
		void SetUniformFloatAt(RHIUniformHandle handle, float x) override;
		void SetUniformFloatAt(RHIUniformHandle handle, float x, float y) override;
		void SetUniformFloatAt(RHIUniformHandle handle, float x, float y, float z) override;
		void SetUniformFloatAt(RHIUniformHandle handle, float x, float y, float z, float w) override;
		void SetUniformIntAt(RHIUniformHandle handle, int x) override;
		void SetUniformMatrixAt(RHIUniformHandle handle, const float *raw) override;
		void SetUniformMatricesAt(RHIUniformHandle handle, int count, const float *raw) override;
		void SetTexture(const std::string &name, const RHITextureRef &texture) override;
		int SetTextureAt(RHIUniformHandle handle, const RHITextureRef &texture) override;
		void SetTextureUnitCursor(int unitOffset) override;
		void BindTextureUnit(const RHITextureRef &texture) override;
		void Draw(unsigned int vertexCount, unsigned int firstVertex = 0) override;
		void DrawIndexed(unsigned int indexCount, unsigned int firstIndex = 0, int vertexOffset = 0) override;
		void DrawInstanced(unsigned int vertexCount, unsigned int instanceCount, unsigned int firstVertex = 0) override;
		void DrawIndexedInstanced(unsigned int indexCount, unsigned int instanceCount, unsigned int firstIndex = 0, int vertexOffset = 0) override;
		bool CopyBuffer(const RHIBufferRef &src, const RHIBufferRef &dst, size_t srcOffset, size_t dstOffset, size_t size) override;
		bool PrepareIndirectBatch(const RHIIndirectBatchRef &batch) override;
		bool DrawIndexedIndirect(const RHIIndirectBatchRef &batch) override;
		void Dispatch(unsigned int groupsX, unsigned int groupsY, unsigned int groupsZ) override;
		void Barrier() override;
		void Barrier(RHIHazard hazard) override;
		void Blit(const RHITextureRef &src, const RHITextureRef &dst, int srcWidth, int srcHeight, int dstWidth, int dstHeight, bool linearFilter = false) override;

	private:
		struct TargetState
		{
			D3D12RenderTargetSetRef Targets;
			bool Backbuffer = false;
			int Width = 0;
			int Height = 0;
			D3D12_VIEWPORT Viewport = { 0, 0, 1, 1, 0.0f, 1.0f };
			D3D12_RECT Scissor = { 0, 0, 1, 1 };
			bool ScissorEnabled = false;
			int ScissorX = 0;
			int ScissorY = 0;
			int ScissorW = 0;
			int ScissorH = 0;
			bool SRGBWrite = true;
		};

		void Retain(const std::shared_ptr<const void> &resource) const;
		void AdoptModule(const D3D12ShaderModuleRef &module);
		void UpdateTargetFormats();
		void ResetTargetViewport();
		void UpdateNativeScissor();
		void BindTargetViews();
		bool IsCurrentAttachment(const D3D12Texture *texture) const;
		void ClearAttachments(ClearMode mode, const Color &color, bool clearUInt, unsigned int uintValue);
		bool FlushGraphics(ID3D12PipelineState **outPso = nullptr);
		bool FlushRootBindings(bool compute, ID3D12GraphicsCommandList *commands);
		void RecordActiveUavBarriers();
		void DrawLoopClosureNonIndexed(unsigned int firstVertex, unsigned int vertexCount, unsigned int instanceCount);
		void DrawLoopClosureIndexed(unsigned int instanceCount, unsigned int firstIndex,
			unsigned int indexCount, int vertexOffset);
		void WriteUniform(const std::string &name, const void *data, size_t size);
		void WriteUniformAt(RHIUniformHandle handle, const void *data, size_t size);

		D3D12TextureRef ResolveTexture(const std::string &name, unsigned int element = 0) const;
		D3D12TextureRef ResolveFallbackTexture(uint32_t srvDimension);
		D3D12BufferRef ResolveStorageBuffer(const D3D12SidecarResource &resource) const;
		D3D12_CPU_DESCRIPTOR_HANDLE GetComparisonSampler();
		D3D12Buffer *GetConstantsBuffer();
		void BuildMeshLayout(std::vector<RHIVertexAttribute> &out) const;
		const std::vector<RHIVertexAttribute> *CurrentVertexLayout();
		static RHIVertexFormat MeshChannelFormat(int components, bool integer);

		RHID3D12Device *m_Device = nullptr;
		D3D12PipelineCache m_PipelineCache;
		D3D12UniformState m_Uniforms;
		D3D12ShaderModuleRef m_CurrentModule;
		D3D12GraphicsPipelineRef m_CurrentPipeline;
		RHIGraphicsPipelineDesc m_DefaultGraphicsDesc;
		D3D12PsoStateKey m_State;
		DXGI_FORMAT m_DepthFormat = DXGI_FORMAT_UNKNOWN;
		ID3D12PipelineState *m_BoundGraphicsPso = nullptr;
		ID3D12RootSignature *m_BoundGraphicsRootSignature = nullptr;
		ID3D12RootSignature *m_BoundComputeRootSignature = nullptr;
		D3D_PRIMITIVE_TOPOLOGY m_BoundTopology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;

		D3D12RenderTargetSetRef m_Targets;
		bool m_Backbuffer = false;
		int m_TargetWidth = 0;
		int m_TargetHeight = 0;
		D3D12_VIEWPORT m_Viewport = { 0, 0, 1, 1, 0.0f, 1.0f };
		D3D12_RECT m_Scissor = { 0, 0, 1, 1 };
		bool m_ScissorEnabled = false;
		int m_ScissorX = 0;
		int m_ScissorY = 0;
		int m_ScissorW = 0;
		int m_ScissorH = 0;
		bool m_SRGBWriteEnabled = true;
		std::vector<TargetState> m_TargetStack;

		int m_TextureCursor = 0;
		std::unordered_map<std::string, D3D12TextureRef> m_Textures;
		std::unordered_map<unsigned int, D3D12BufferRef> m_StorageBuffers;
		std::unordered_map<std::string, D3D12BufferRef> m_NamedStorageBuffers;

		std::array<D3D12BufferRef, MAX_VERTEX_STREAMS> m_VertexStreams;
		D3D12BufferRef m_IndexBuffer;
		std::array<RHIMeshChannelDesc, RHIMeshGeometryDesc::MAX_CHANNELS> m_MeshChannels;
		int m_MeshChannelCount = 0;
		D3D12BufferRef m_InstanceBuffer;
		bool m_HasInstanceStream = false;
		std::array<std::string, 4> m_InstanceAttrNames;
		std::vector<RHIVertexAttribute> m_MeshLayout;
		std::vector<D3D12BufferRef> m_ActiveUavBuffers;

		D3D12BufferRef m_DummyBuffer;
		D3D12BufferRef m_DummySrvBuffer;
		D3D12BufferRef m_ConstantsBuffer;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_ComparisonSamplerHeap;
		D3D12_CPU_DESCRIPTOR_HANDLE m_ComparisonSampler = {};
		Microsoft::WRL::ComPtr<ID3D12Resource> m_LoopClosureIndex;
		D3D12_RESOURCE_STATES m_LoopClosureIndexState = D3D12_RESOURCE_STATE_COPY_DEST;
	};

	using D3D12CommandListRef = std::shared_ptr<D3D12CommandList>;
}

#endif // FURY_RHI_D3D12

#endif // _FURY_RHI_D3D12_COMMAND_LIST_H_
