#ifndef _FURY_RHI_WEBGPU_COMMAND_LIST_H_
#define _FURY_RHI_WEBGPU_COMMAND_LIST_H_

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

#include "Fury/RHI/RHICommandList.h"
#include "Fury/RHI/WebGPU/WebGPUGraphicsPipeline.h"
#include "Fury/RHI/WebGPU/WebGPURenderTargets.h"

namespace fury
{
	class WebGPUCommandList final : public RHICommandList
	{
	public:
		explicit WebGPUCommandList(webgpu::WgpuContext& context);
		~WebGPUCommandList() override;

		void BeginFrame();
		void BeginRenderTargets(const RHIRenderTargetSetRef& targets, ClearMode clear, const Color& clearColor) override;
		void BeginBackbuffer(int width, int height, ClearMode clear, const Color& clearColor) override;
		void EndRenderTargets() override;
		bool HasDepthAttachment() const override;
		bool HasOpenPass() const { return m_Pass != nullptr; }
		void SetViewport(int x, int y, int width, int height) override;
		void SetScissor(bool enabled, int x, int y, int width, int height) override;
		void Clear(ClearMode mode, const Color& color) override;
		void ClearColorUInt(unsigned int value) override;
		void SetPipeline(const RHIGraphicsPipelineRef& pipeline) override;
		void BindShaderModule(const RHIShaderModuleRef& module) override;
		void SetRasterState(BlendMode blend, CompareMode depthFunc, bool depthTest, bool depthWrite, CullMode cull) override;
		void SetBlendMode(BlendMode mode) override;
		void SetDepthState(CompareMode func, bool test, bool write) override;
		void SetCullMode(CullMode mode) override;
		void SetColorWriteEnabled(bool enabled) override;
		void SetBlendEnabled(unsigned int attachment, bool enabled) override;
		void SetSRGBWriteEnabled(bool enabled) override { (void)enabled; }
		void PushRenderTarget() override;
		void PopRenderTarget() override;
		void SetPrimitiveMode(RHIPrimitiveMode mode) override;
		void SetFillMode(RHIFillMode mode) override;
		void SetDepthBias(float factor, float units) override;
		void SetVertexBuffer(const RHIBufferRef& buffer, unsigned int stream) override;
		void SetIndexBuffer(const RHIBufferRef& buffer) override;
		void SetMeshGeometry(const RHIMeshGeometryDesc& desc) override;
		void SetInstanceMatrixStream(const RHIBufferRef& buffer, const char* const attrNames[4]) override;
		void SetStorageBuffer(unsigned int binding, const RHIBufferRef& buffer) override;
		void ClearStorageBuffer(const RHIBufferRef& buffer, std::uint32_t value) override;
		RHIUniformHandle ResolveUniform(const std::string& name) override;
		void SetUniformFloat(const std::string& name, float v0) override;
		void SetUniformFloat(const std::string& name, float v0, float v1) override;
		void SetUniformFloat(const std::string& name, float v0, float v1, float v2) override;
		void SetUniformFloat(const std::string& name, float v0, float v1, float v2, float v3) override;
		void SetUniformFloatArray(const std::string& name, int size, int count, const float* value) override;
		void SetUniformInt(const std::string& name, int v0) override;
		void SetUniformInt(const std::string& name, int v0, int v1) override;
		void SetUniformInt(const std::string& name, int v0, int v1, int v2) override;
		void SetUniformInt(const std::string& name, int v0, int v1, int v2, int v3) override;
		void SetUniformIntArray(const std::string& name, int size, int count, const int* value) override;
		void SetUniformUInt(const std::string& name, unsigned int v0) override;
		void SetUniformMatrix(const std::string& name, const Matrix4& matrix) override;
		void SetUniformMatrix(const std::string& name, const float* raw) override;
		void SetUniformMatrices(const std::string& name, int count, const float* raw) override;
		void SetUniformFloatAt(RHIUniformHandle handle, float x) override;
		void SetUniformFloatAt(RHIUniformHandle handle, float x, float y) override;
		void SetUniformFloatAt(RHIUniformHandle handle, float x, float y, float z) override;
		void SetUniformFloatAt(RHIUniformHandle handle, float x, float y, float z, float w) override;
		void SetUniformIntAt(RHIUniformHandle handle, int x) override;
		void SetUniformMatrixAt(RHIUniformHandle handle, const float* raw) override;
		void SetUniformMatricesAt(RHIUniformHandle handle, int count, const float* raw) override;
		void SetTexture(const std::string& name, const RHITextureRef& texture) override;
		int SetTextureAt(RHIUniformHandle handle, const RHITextureRef& texture) override;
		void SetTextureUnitCursor(int unitOffset) override;
		void BindTextureUnit(const RHITextureRef& texture) override;
		void Draw(unsigned int vertexCount, unsigned int firstVertex) override;
		void DrawIndexed(unsigned int indexCount, unsigned int firstIndex, int vertexOffset) override;
		void DrawInstanced(unsigned int vertexCount, unsigned int instanceCount, unsigned int firstVertex) override;
		void DrawIndexedInstanced(unsigned int indexCount, unsigned int instanceCount, unsigned int firstIndex, int vertexOffset) override;
		bool CopyBuffer(const RHIBufferRef& source, const RHIBufferRef& destination, size_t size, size_t sourceOffset, size_t destinationOffset) override;
		void Dispatch(unsigned int groupsX, unsigned int groupsY, unsigned int groupsZ) override;
		void Barrier() override { EndRenderTargets(); }
		void Blit(const RHITextureRef& src, const RHITextureRef& dst, int srcWidth, int srcHeight,
			int dstWidth, int dstHeight, bool linearFilter) override;

	private:
		struct StageState
		{
			std::vector<unsigned char> Constants;
			std::unordered_map<int, RHITextureRef> Textures;
			WGPUBindGroupLayout Layout = nullptr;
			std::string LayoutKey;
			WGPUBuffer Arena = nullptr;
			size_t Capacity = 0;
			size_t Offset = 0;
			std::unordered_map<std::string, WGPUBindGroup> Groups;
		};
		struct VertexStream
		{
			RHIBufferRef Buffer;
			uint64_t Stride = 0;
			WGPUVertexStepMode StepMode = WGPUVertexStepMode_Vertex;
			std::vector<WGPUVertexAttribute> Attributes;
		};
		struct SavedTarget
		{
			RHIRenderTargetSetRef Targets;
			bool Backbuffer = false;
			int X = 0, Y = 0, Width = 0, Height = 0;
		};

		void BeginTarget(const RHIRenderTargetSetRef& targets, bool backbuffer, ClearMode clear, const Color& clearColor);
		void EnsureTargetLayersCurrent();
		WGPUBindGroupLayout GetLayout(unsigned int stageIndex);
		WGPURenderPipeline GetPipeline();
		WGPUBindGroup GetBindGroup(unsigned int stageIndex);
		size_t AllocateUniforms(unsigned int stageIndex);
		void ResetStage(unsigned int stageIndex);
		void WriteUniform(const std::string& name, const void* data, size_t size);
		void WriteUniformAt(RHIUniformHandle handle, const void* data, size_t size);
		RHITextureRef FallbackTexture(const WgslBinding& binding);
		bool IsDepthBinding(unsigned int stageIndex, const WgslBinding& binding);
		void BindVertexStreams();
		void BuildPipelineVertexStreams();
		void BindStage(unsigned int stageIndex);
		void ApplyViewport();

		webgpu::WgpuContext& m_Context;
		RHIShaderModuleRef m_Module;
		RHIGraphicsPipelineRef m_Pipeline;
		WGPURenderPassEncoder m_Pass = nullptr;
		struct TargetLayerState { int Mip = 0, Layer = -1, Face = -1; WGPUTextureView View = nullptr; };
		std::vector<TargetLayerState> m_PassLayers;
		TargetLayerState m_PassDepthLayer;
		RHIRenderTargetSetRef m_Targets;
		bool m_Backbuffer = false;
		bool m_HasDepth = false;
		bool m_Offscreen = false;
		int m_TargetWidth = 0, m_TargetHeight = 0;
		std::vector<WGPUTextureFormat> m_ColorFormats;
		WGPUTextureFormat m_DepthFormat = WGPUTextureFormat_Undefined;
		int m_ViewportX = 0, m_ViewportY = 0, m_ViewportWidth = 0, m_ViewportHeight = 0;
		bool m_Scissor = false;
		int m_ScissorX = 0, m_ScissorY = 0, m_ScissorWidth = 0, m_ScissorHeight = 0;
		std::vector<SavedTarget> m_SavedTargets;
		StageState m_Stages[2];
		std::unordered_map<std::string, WGPURenderPipeline> m_Pipelines;
		std::unordered_map<std::string, WGPUBindGroupLayout> m_Layouts;
		std::vector<VertexStream> m_VertexStreams;
		RHIBufferRef m_IndexBuffer;
		RHIBufferRef m_VertexBufferAliases[8];
		bool m_UsePipelineLayout = false;
		RHIBufferRef m_ConstantBuffer;
		RHITextureRef m_Fallback2D;
		RHITextureRef m_FallbackArray;
		RHITextureRef m_FallbackCube;
		RHITextureRef m_Fallback3D;
		BlendMode m_Blend = BlendMode::REPLACE;
		CompareMode m_DepthFunc = CompareMode::LESS;
		bool m_DepthTest = true, m_DepthWrite = true, m_ColorWrite = true;
		CullMode m_Cull = CullMode::BACK;
		RHIPrimitiveMode m_Primitive = RHIPrimitiveMode::TRIANGLES;
		RHIFillMode m_Fill = RHIFillMode::SOLID;
		float m_DepthBiasFactor = 0.0f, m_DepthBiasUnits = 0.0f;
		bool m_BlendEnabled[8] = { true, true, true, true, true, true, true, true };
		int m_TextureCursor = 0;
		uint64_t m_PipelineHits = 0, m_PipelineCreates = 0;
		uint64_t m_LayoutHits = 0, m_LayoutCreates = 0;
		uint64_t m_GroupHits = 0, m_GroupCreates = 0;
		uint64_t m_UniformWrites = 0;
	};
}

#endif
