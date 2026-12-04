#ifndef _FURY_RHI_METAL_DEVICE_H_
#define _FURY_RHI_METAL_DEVICE_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_METAL

#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>

#include <map>

#include "Fury/RHI/RHIDevice.h"
#include "Fury/RHI/Metal/MetalCommandList.h"
#include "Fury/RHI/Metal/MetalShaderModule.h"

namespace fury
{
	class FURY_API RHIMetalDevice : public RHIDevice
	{
	public:

		struct PSOKey
		{
			const MetalShaderModule *Module = nullptr;
			const MTL::Function *VertexFunction = nullptr;
			const MTL::Function *FragmentFunction = nullptr;
			BlendMode Blend = BlendMode::REPLACE;
			bool ColorWrite = true;
			bool BlendEnabled[4] = { true, true, true, true };
			uint8_t ColorFormats[4] = { 0, 0, 0, 0 };
			uint8_t DepthFormat = 0;
			uint32_t VertexHash = 0;

			bool Indirect = false;

			bool operator<(const PSOKey &o) const;
		};

		struct PSOEntry
		{
			MTL::RenderPipelineState *PSO = nullptr;
			MTL::Function *VertexFunction = nullptr;
			MTL::Function *FragmentFunction = nullptr;
			MetalBindingMaps Maps;
		};

		// Compute pipeline + argument-name reflection, cached per module
		// (no render-target variants: compute PSOs carry no pixel formats).
		struct ComputePSOEntry
		{
			MTL::ComputePipelineState *PSO = nullptr;
			MTL::Function *Function = nullptr;

			std::unordered_map<std::string, int> Uniforms;
		};

	protected:

		sf::WindowBase *m_Window = nullptr;

		CA::MetalLayer *m_Layer = nullptr;

		MTL::Device *m_Device = nullptr;

		MTL::CommandQueue *m_Queue = nullptr;

		RHITextureRef m_FallbackTexture;

		RHICapabilities m_Caps;

		MetalCommandList m_CommandList;

		// One pool + command buffer per frame; the pool's drain recycles the
		// buffer, drawable and pass descriptors.
		NS::AutoreleasePool *m_FramePool = nullptr;

		MTL::CommandBuffer *m_CommandBuffer = nullptr;

		MTL::CommandBuffer *m_LastCommandBuffer = nullptr;

		CA::MetalDrawable *m_Drawable = nullptr;

		// The most recently presented drawable, retained across the frame
		// boundary so between-frame ReadbackBackbuffer calls have a texture
		// to copy (autoreleased drawables die with the frame pool).
		CA::MetalDrawable *m_LastPresented = nullptr;

		MTL::BlitCommandEncoder *m_BlitEncoder = nullptr;

		// Last known drawable size in pixels. SFML window getters do AppKit
		// calls (main thread only), so the render thread never queries the
		// window: the ctor seeds these and BeginBackbuffer dims keep them
		// current (packet.windowW/H is game-thread sourced).
		std::atomic<unsigned int> m_LayerWidth{0};

		std::atomic<unsigned int> m_LayerHeight{0};

		std::map<PSOKey, PSOEntry> m_PSOCache;

		std::map<const MTL::Function *, ComputePSOEntry> m_ComputePSOCache;

		std::map<uint32_t, MTL::DepthStencilState *> m_DepthCache;

		MTL::ComputePipelineState *m_IndirectEncoderPSO = nullptr;

		std::vector<RHIIndirectBatchRef> m_FrameIndirectBatches;

		std::vector<std::shared_ptr<const void>> m_FrameRetainedResources;

		using DynamicArgumentEntry = std::pair<NS::SharedPtr<MTL::Buffer>, std::vector<MetalTextureRef>>;
		std::vector<DynamicArgumentEntry> m_FrameDynamicArguments;

	public:

		RHIMetalDevice(const RHIWindowInfo &window);

		~RHIMetalDevice() override;

		// False when device/queue/layer creation failed (factory returns
		// nullptr then so the fallback chain can run).
		bool IsUsable() const { return m_Device != nullptr && m_Queue != nullptr && m_Layer != nullptr; }

		bool InitializeIndirectEncoding();

		RHIBackend GetBackend() const override { return RHIBackend::METAL; }

		const RHICapabilities &GetCapabilities() const override { return m_Caps; }

		// 1x1 white texture bound to sampler slots that have no texture:
		// Metal sampling an unbound texture is undefined.
		const RHITextureRef &GetFallbackTexture();

		void SetClusteredLightingSupported(bool supported) override { m_Caps.SupportsClusteredLighting = supported; }

		void SetVisibilityCapabilities(bool compute64, bool fragment64, bool primitiveID, bool compatibility32) override
		{
			m_Caps.SupportsBufferAtomicMinMax64Compute |= compute64;
			m_Caps.SupportsBufferAtomicMinMax64Fragment |= fragment64;
			m_Caps.SupportsFragmentPrimitiveID |= primitiveID;
			m_Caps.SupportsVisibilityCompatibility32 |= compatibility32;
			m_Caps.SupportsVisibilityPacked64 |= compute64 && fragment64;
			if (compute64 || compatibility32)
				m_Caps.MaxVisibilityPixels = m_Device->maxBufferLength() / 8u;
		}

		void ResetVisibilityCapabilities() override
		{
			m_Caps.SupportsBufferAtomicMinMax64Compute = false;
			m_Caps.SupportsBufferAtomicMinMax64Fragment = false;
			m_Caps.SupportsFragmentPrimitiveID = false;
			m_Caps.SupportsVisibilityCompatibility32 = false;
			m_Caps.SupportsVisibilityPacked64 = false;
		}

		RHITextureRef CreateTexture(const RHITextureDesc &desc) override;

		void UpdateTexture(const RHITextureRef &texture, const void *data, size_t size, int mipLevel = 0, int layer = -1) override;

		void RetainResourceForFrame(const std::shared_ptr<const void> &resource) override;

		void UpdateTextureFloat32(const RHITextureRef &texture, const float *data, size_t componentCount, int mipLevel = 0, int layer = -1) override;

		void GenerateMipmaps(const RHITextureRef &texture) override;

		void UpdateSampler(const RHITextureRef &texture, const RHISamplerDesc &sampler) override;

		RHIBufferRef CreateBuffer(const RHIBufferDesc &desc, const void *initialData = nullptr) override;

		void UpdateBuffer(const RHIBufferRef &buffer, const void *data, size_t size, size_t offset = 0) override;

		RHIIndirectBatchRef CreateIndirectBatch(const RHIIndirectBatchDesc &desc) override;

		bool ReadbackBuffer(const RHIBufferReadbackRequest &request, RHIBufferReadbackResult &out) override;

		RHIShaderModuleRef CreateShaderModule(const std::string &name, const RHIShaderBlob &vertex, const RHIShaderBlob &fragment, const RHIShaderBlob &geometry) override;

		RHIShaderModuleRef CreateComputeModule(const std::string &name, const RHIShaderBlob &compute) override;

		RHIGraphicsPipelineRef CreateGraphicsPipeline(const RHIGraphicsPipelineDesc &desc, const RHIShaderModuleRef &shaders) override;

		RHIRenderTargetSetRef CreateRenderTargetSet(const RHIRenderTargetSetDesc &desc) override;

		RHICommandList *GetCommandList() override { return &m_CommandList; }

		void BeginFrame() override;

		void EndFrame() override;

		void Present() override;

		// UI overlay: the ImGui Metal renderer draws the editor/game UI
		// into the backbuffer (the window is not a GL context here).
		bool InitUiRenderer() override;

		void ShutdownUiRenderer() override;

		void DrawUiOverlay(void *drawData) override;

		bool Readback(const RHITextureRef &texture, RHIPixelData &out) override;

		bool ReadbackBackbuffer(RHIPixelData &out) override;

		bool ReadbackPixelUInt(const RHITextureRef &texture, int x, int y, unsigned int &out) override;

		void RetireDeletedResources() override {}

		// Backend-internal accessors (command list + readbacks).
		MTL::Device *GetMTLDevice() const { return m_Device; }

		MTL::CommandBuffer *GetCommandBuffer() const { return m_CommandBuffer; }

		CA::MetalLayer *GetLayer() const { return m_Layer; }

		// Lazily acquired per frame; nullptr when the layer has no drawable
		// yet (minimized window).
		CA::MetalDrawable *GetDrawable();

		// Ends any open render encoder and hands out a blit encoder on the
		// frame command buffer (mipmap generation, readback copies).
		MTL::BlitCommandEncoder *GetBlitEncoder();

		void EndBlitEncoder();

		// nullptr on creation failure; Maps are built once at creation.
		const PSOEntry *GetOrCreatePSO(const PSOKey &key,
			const std::vector<RHIVertexAttribute> *vertexLayout);

		// nullptr when the module has no compute function or PSO creation
		// fails; Uniforms maps argument names to native buffer indices.
		const ComputePSOEntry *GetOrCreateComputePSO(const MetalShaderModule *module);

		MTL::DepthStencilState *GetDepthState(CompareMode func, bool write);

		MTL::ComputePipelineState *GetIndirectEncoderPSO() const { return m_IndirectEncoderPSO; }

		void RetainIndirectBatch(const RHIIndirectBatchRef &batch);

		void RetainDynamicArguments(MTL::Buffer *buffer, std::vector<MetalTextureRef> textures);

		void EndEncoders();

		void SyncLayerSize();

		// Command list reports the current backbuffer dims (game-thread
		// sourced); the layer resizes on change.
		void SetBackbufferSize(unsigned int width, unsigned int height);
	};
}

#endif // FURY_RHI_METAL

#endif // _FURY_RHI_METAL_DEVICE_H_
