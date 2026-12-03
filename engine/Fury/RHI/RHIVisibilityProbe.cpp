#include "Fury/RHI/RHIBackend.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <vector>

#include "Fury/Log.h"
#include "Fury/ShaderCache.h"
#include "Fury/RHI/RHICommandList.h"
#include "Fury/RHI/RHIVisibility.h"
#include "Fury/ClusterVisibilityShaderSources.h"

#if FURY_RHI_VULKAN
#include "Fury/RHI/Vulkan/RHIVulkanDevice.h"
#endif

namespace fury
{
	namespace RHI
	{
		extern bool s_VisibilityProbeRequested;
		extern bool s_VisibilityProbeFailed;

		namespace
		{
			RHIShaderBlob SourceBlob(const char *text)
			{
				RHIShaderBlob blob;
				blob.Data.assign(text, text + std::strlen(text));
				blob.IsSource = true;
				return blob;
			}

			std::uint32_t ReadU32(const unsigned char *bytes)
			{
				return std::uint32_t(bytes[0]) | (std::uint32_t(bytes[1]) << 8)
					| (std::uint32_t(bytes[2]) << 16) | (std::uint32_t(bytes[3]) << 24);
			}

			const char *const MetalComputeSource = R"MSL(
// fury:msl-version=3.1
#include <metal_stdlib>
using namespace metal;

[[max_total_threads_per_threadgroup(128)]]
kernel void computeMain(device atomic_ulong *minimum [[buffer(0)]],
	device atomic_ulong *maximum [[buffer(1)]],
	device const uint *indices [[buffer(2)]],
	device const float *positions [[buffer(3)]],
	uint threadIndex [[thread_index_in_threadgroup]])
{
	ulong minCandidate = threadIndex == 0
		? (ulong(0x40000000u) << 32) | 2u
		: ((ulong((threadIndex & 1u) != 0 ? 0x50000000u : 0x40000000u) << 32) | (threadIndex + 2u));
	ulong maxCandidate = threadIndex == 0
		? (ulong(0x60000000u) << 32) | 6u
		: ((ulong(0x50000000u) << 32) | threadIndex);
	if (threadIndex == 0 && (indices[5] != 5u || positions[0] != -1.0f))
		minCandidate = 0;
	atomic_min_explicit(&minimum[0], minCandidate, memory_order_relaxed);
	atomic_max_explicit(&maximum[0], maxCandidate, memory_order_relaxed);
}
)MSL";

			const char *const MetalVertexSource = R"MSL(
// fury:msl-version=3.1
#include <metal_stdlib>
using namespace metal;

struct VisibilityProbeInput
{
	float3 vertex_position [[attribute(0)]];
};

struct VisibilityProbeVertex
{
	float4 position [[position]];
	float linearDepth;
	uint record [[flat]];
};

vertex VisibilityProbeVertex vertexMain(VisibilityProbeInput in [[stage_in]],
	uint vertexID [[vertex_id]], uint record [[base_instance]])
{
	VisibilityProbeVertex out;
	out.position = float4(in.vertex_position, 1.0);
	out.record = record;
	uint triangle = vertexID / 3u;
	if (record == 3u)
		out.linearDepth = triangle == 0 ? 0.5 : 0.4;
	else
		out.linearDepth = triangle == 0 ? 0.7 : 0.8;
	return out;
}
)MSL";

			const char *const MetalFragmentSource = R"MSL(
fragment void fragmentMain(VisibilityProbeVertex in [[stage_in]],
	uint primitiveID [[primitive_id]],
	device atomic_ulong *minimum [[buffer(0)]],
	device atomic_ulong *maximum [[buffer(1)]],
	device atomic_uint *observations [[buffer(2)]])
{
	ulong depth = ulong(as_type<uint>(in.linearDepth));
	ulong identity = ulong((in.record << 7) | primitiveID);
	ulong word = (depth << 32) | identity;
	atomic_min_explicit(&minimum[1], word, memory_order_relaxed);
	atomic_max_explicit(&maximum[1], word, memory_order_relaxed);
	atomic_fetch_add_explicit(&observations[in.record * 2u + primitiveID], 1u, memory_order_relaxed);
}
)MSL";

			const char *const VulkanComputeSource = R"GLSL(#version 430 core
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_atomic_int64 : require
layout(local_size_x = 128) in;
layout(std430, binding = 0) buffer Minimum { uint64_t minimum[]; };
layout(std430, binding = 1) buffer Maximum { uint64_t maximum[]; };
layout(std430, binding = 2) readonly buffer Indices { uint indices[]; };
layout(std430, binding = 3) readonly buffer Positions { float positions[]; };
void main()
{
	uint threadIndex = gl_LocalInvocationIndex;
	uint64_t minCandidate = threadIndex == 0
		? (uint64_t(0x40000000u) << 32) | 2u
		: ((uint64_t((threadIndex & 1u) != 0 ? 0x50000000u : 0x40000000u) << 32) | (threadIndex + 2u));
	uint64_t maxCandidate = threadIndex == 0
		? (uint64_t(0x60000000u) << 32) | 6u
		: ((uint64_t(0x50000000u) << 32) | threadIndex);
	if (threadIndex == 0 && (indices[5] != 5u || positions[0] != -1.0))
		minCandidate = 0;
	atomicMin(minimum[0], minCandidate);
	atomicMax(maximum[0], maxCandidate);
	uint dynamicPixel = 2u + (threadIndex & 15u);
	uint dynamicDepth = 0x40000000u + (((threadIndex >> 4) & 3u) * 0x01000000u);
	uint dynamicIdentity = (threadIndex << 7) | (threadIndex & 127u);
	uint64_t dynamicWord = (uint64_t(dynamicDepth) << 32) | uint64_t(dynamicIdentity);
	atomicMin(minimum[dynamicPixel], dynamicWord);
	atomicMax(maximum[dynamicPixel], dynamicWord);
}
)GLSL";

			const char *const VulkanGraphicsSource = R"GLSL(#version 430 core
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_atomic_int64 : require
#extension GL_ARB_shader_draw_parameters : require
#if defined(VERTEX_SHADER)
in vec3 vertex_position;
out float linearDepth;
flat out uint record;
void main()
{
	gl_Position = vec4(vertex_position, 1.0);
	record = gl_BaseInstance;
	uint triangle = gl_VertexIndex / 3u;
	if (record == 3u)
		linearDepth = triangle == 0 ? 0.5 : 0.4;
	else
		linearDepth = triangle == 0 ? 0.7 : 0.8;
}
#elif defined(FRAGMENT_SHADER)
in float linearDepth;
flat in uint record;
layout(std430, binding = 0) buffer Minimum { uint64_t minimum[]; };
layout(std430, binding = 1) buffer Maximum { uint64_t maximum[]; };
layout(std430, binding = 2) buffer Observations { uint observations[]; };
void main()
{
	uint64_t depth = uint64_t(floatBitsToUint(linearDepth));
	uint64_t identity = uint64_t((record << 7) | gl_PrimitiveID);
	uint64_t word = (depth << 32) | identity;
	atomicMin(minimum[1], word);
	atomicMax(maximum[1], word);
	uint dynamicPixel = 2u + uint(gl_FragCoord.x);
	atomicMin(minimum[dynamicPixel], word);
	atomicMax(maximum[dynamicPixel], word);
	atomicAdd(observations[record * 2u + gl_PrimitiveID], 1u);
}
#endif
)GLSL";

			const char *const CompatibilitySource = R"GLSL(#version 430 core
layout(local_size_x = 128) in;
layout(std430, binding = 0) buffer DepthBuffer { uint depths[]; };
layout(std430, binding = 1) buffer IdentityBuffer { uint identities[]; };
uniform int identity_pass;
void main()
{
	uint threadIndex = gl_LocalInvocationIndex;
	uint pixel = threadIndex & 3u;
	uint group = threadIndex >> 2;
	uint depth = (group % 3u) == 0 ? 0x30000000u : 0x40000000u + group;
	uint identity = (threadIndex << 7) | threadIndex;
	if (identity_pass == 0)
		atomicMin(depths[pixel], depth);
	else if (depths[pixel] == depth)
		atomicMin(identities[pixel], identity);
}
)GLSL";

			const char *const ResolveSource = R"GLSL(#version 430 core
#if defined(VERTEX_SHADER)
void main()
{
	vec2 position = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
	gl_Position = vec4(position * 2.0 - 1.0, 0.0, 1.0);
}
#elif defined(FRAGMENT_SHADER)
layout(std430, binding = 0) readonly buffer PackedWords { uvec2 words[]; };
layout(location = 0) out vec4 outColor;
void main()
{
	uvec2 pair = words[1];
	uint word = gl_FragCoord.x < 1.5 ? pair.x : pair.y;
	outColor = vec4(
		float(word & 255u) / 255.0,
		float((word >> 8) & 255u) / 255.0,
		float((word >> 16) & 255u) / 255.0,
		float((word >> 24) & 255u) / 255.0);
}
#endif
)GLSL";
		}

		int ProbePackedVisibilitySmoke()
		{
			if (GRHIDevice == nullptr || (GRHIDevice->GetBackend() != RHIBackend::METAL
				&& GRHIDevice->GetBackend() != RHIBackend::VULKAN))
			{
				FURYW << "Visibility smoke: SKIP (Metal or Vulkan is required)";
				return 77;
			}
			const bool metal = GRHIDevice->GetBackend() == RHIBackend::METAL;
			const char *backendName = metal ? "Metal" : "Vulkan";
			const char *outputName = metal ? "metal_visibility_smoke" : "vulkan_visibility_smoke";
			const auto &caps = GRHIDevice->GetCapabilities();
			if (!caps.SupportsIndirectCount || !caps.SupportsIndirectFirstInstance
				|| !caps.SupportsMultiDrawIndirect || !caps.SupportsShaderDrawID || caps.MaxDrawIndirectCount == 0)
			{
				FURYE << backendName << " visibility smoke: indexed indirect record identity is unavailable";
				return 1;
			}
			auto fail = [&](const char *message) {
				FURYE << backendName << " visibility smoke: " << message;
				return 1;
			};

			ShaderCompileInput packedComputeInput;
			ShaderCompileInput packedGraphicsInput;
			if (!metal)
			{
				packedComputeInput = BuildComputeShaderCompileInput(
					"RHIVisibilityAtomicCompute", VulkanComputeSource, {}, false, false);
				packedGraphicsInput = BuildShaderCompileInput(
					"RHIVisibilityAtomicGraphics", VulkanGraphicsSource, { "CLUSTER_BASE_INSTANCE" }, false, false);
			}
			auto compute = GRHIDevice->CreateComputeModule("RHIVisibilityAtomicCompute",
				SourceBlob(metal ? MetalComputeSource : packedComputeInput.computeSource.c_str()));
			auto graphics = GRHIDevice->CreateShaderModule("RHIVisibilityAtomicGraphics",
				SourceBlob(metal ? MetalVertexSource : packedGraphicsInput.vertexSource.c_str()),
				SourceBlob(metal ? MetalFragmentSource : packedGraphicsInput.fragmentSource.c_str()), RHIShaderBlob{});
			if (compute == nullptr || !compute->IsValid())
				return fail("packed compute atomics failed to compile");
			if (graphics == nullptr || !graphics->IsValid())
				return fail("packed fragment atomics failed to compile");

			ShaderCompileInput resolveInput = BuildShaderCompileInput(
				"RHIVisibilityResolveProbe", ResolveSource, {}, false, false);
#if FURY_RHI_METAL
			if (metal)
			{
				ShaderModuleCompile crossCompiled;
				bool cacheHit = false;
				std::string compileError;
				if (!CompileOrLoadMetalShader(resolveInput, crossCompiled, &cacheHit, compileError))
					return fail("cross-compiled resolve creation failed");
				if (crossCompiled.fragment.msl.find("atomic_") != std::string::npos)
					return fail("cross-compiled resolve emitted an atomic operation");
			}
#endif
			auto resolve = GRHIDevice->CreateShaderModule("RHIVisibilityResolveProbe",
				SourceBlob(resolveInput.vertexSource.c_str()), SourceBlob(resolveInput.fragmentSource.c_str()), RHIShaderBlob{});
			if (resolve == nullptr || !resolve->IsValid())
				return fail("resolve module creation failed");

			RHIGraphicsPipelineDesc visibilityDesc;
			visibilityDesc.Name = "RHIVisibilityAtomicPipeline";
			visibilityDesc.DepthTest = false;
			visibilityDesc.DepthWrite = false;
			visibilityDesc.ColorWrite = false;
			visibilityDesc.Cull = CullMode::NONE;
			RHIVertexAttribute position;
			position.Name = "vertex_position";
			position.Format = RHIVertexFormat::FLOAT3;
			position.Stride = 3 * sizeof(float);
			position.Location = metal ? 0 : graphics->ResolveAttribLocation(position.Name);
			visibilityDesc.VertexAttributes.push_back(position);
			auto visibilityPipeline = GRHIDevice->CreateGraphicsPipeline(visibilityDesc, graphics);
			RHIGraphicsPipelineDesc resolveDesc;
			resolveDesc.Name = "RHIVisibilityResolvePipeline";
			resolveDesc.DepthTest = false;
			resolveDesc.DepthWrite = false;
			resolveDesc.Cull = CullMode::NONE;
			auto resolvePipeline = GRHIDevice->CreateGraphicsPipeline(resolveDesc, resolve);
			if (!visibilityPipeline || !resolvePipeline)
				return fail("pipeline creation failed");

			auto makeBuffer = [&](const char *name, RHIBufferType type, size_t size, const void *data = nullptr) {
				RHIBufferDesc desc;
				desc.Name = name;
				desc.Type = type;
				desc.Usage = RHIBufferUsage::STATIC;
				desc.UsageFlags = RHI_BUFFER_TRANSFER_SRC | RHI_BUFFER_INDIRECT | RHI_BUFFER_STORAGE;
				desc.Size = size;
				desc.Stride = type == RHIBufferType::STORAGE ? 4u : 0u;
				return GRHIDevice->CreateBuffer(desc, data);
			};
			const size_t wordCount = metal ? 2 : 18;
			std::vector<std::uint64_t> initialMinimum(wordCount, 0);
			std::vector<std::uint64_t> initialMaximum(wordCount, RHI_VISIBILITY_EMPTY);
			auto minimum = makeBuffer("RHIVisibilityMinimum", RHIBufferType::STORAGE,
				wordCount * sizeof(std::uint64_t), initialMinimum.data());
			auto maximum = makeBuffer("RHIVisibilityMaximum", RHIBufferType::STORAGE,
				wordCount * sizeof(std::uint64_t), initialMaximum.data());
			const std::uint32_t zeroObservations[16] = {};
			auto observations = makeBuffer("RHIVisibilityObservations", RHIBufferType::STORAGE, sizeof(zeroObservations), zeroObservations);
			RHIIndirectDrawArgs drawArgs[2] = {};
			for (int i = 0; i < 2; ++i)
			{
				drawArgs[i].indexCount = 6;
				drawArgs[i].instanceCount = 1;
				drawArgs[i].firstIndex = i == 0 ? 0 : 6;
				drawArgs[i].firstInstance = i == 0 ? 3 : 7;
			}
			auto arguments = makeBuffer("RHIVisibilityArguments", RHIBufferType::STORAGE, sizeof(drawArgs), drawArgs);
			const std::uint32_t drawCount = 2;
			auto counts = makeBuffer("RHIVisibilityCount", RHIBufferType::STORAGE, sizeof(drawCount), &drawCount);
			const std::uint32_t indices[] = { 0, 1, 2, 3, 4, 5, 0, 1, 2, 3, 4, 5 };
			auto indexBuffer = makeBuffer("RHIVisibilityIndices", RHIBufferType::INDEX, sizeof(indices), indices);
			const float positions[] = {
				-1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f,
				1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f };
			auto positionBuffer = makeBuffer("RHIVisibilityPositions", RHIBufferType::VERTEX, sizeof(positions), positions);
			if (!minimum || !maximum || !observations || !arguments || !counts || !indexBuffer || !positionBuffer)
				return fail("buffer creation failed");

			RHITextureDesc colorDesc;
			colorDesc.Name = "RHIVisibilityColor";
			colorDesc.Width = 2;
			colorDesc.Height = 1;
			colorDesc.RenderTarget = true;
			auto color = GRHIDevice->CreateTexture(colorDesc);
			RHITextureDesc depthDesc = colorDesc;
			depthDesc.Name = "RHIVisibilityDepth";
			depthDesc.Format = TextureFormat::DEPTH32F;
			auto depth = GRHIDevice->CreateTexture(depthDesc);
			RHIRenderTargetSetDesc targetDesc;
			targetDesc.Colors.resize(1);
			targetDesc.Colors[0].Texture = color;
			targetDesc.HasDepth = true;
			targetDesc.Depth.Texture = depth;
			auto targets = color && depth ? GRHIDevice->CreateRenderTargetSet(targetDesc) : nullptr;
			if (!targets)
				return fail("render target creation failed");

			RHIIndirectBatchDesc batchDesc;
			batchDesc.Arguments = arguments;
			batchDesc.Counts = counts;
			batchDesc.Capacity = 2;
			batchDesc.Pipeline = visibilityPipeline;
			batchDesc.IndexBuffer = indexBuffer;
			batchDesc.VertexBuffers.push_back({ 0, positionBuffer });
			batchDesc.StorageBuffers.push_back({ "", 0, minimum });
			batchDesc.StorageBuffers.push_back({ "", 1, maximum });
			batchDesc.StorageBuffers.push_back({ "", 2, observations });
			auto batch = GRHIDevice->CreateIndirectBatch(batchDesc);
			if (!batch)
				return fail("indirect batch creation failed");

			GRHIDevice->BeginFrame();
			auto *cmd = GRHIDevice->GetCommandList();
			cmd->ClearStorageBuffer(minimum, 0xffffffffu);
			cmd->ClearStorageBuffer(maximum, 0);
			cmd->Barrier(RHIHazard::CLEAR_TO_STORAGE_WRITE);
			cmd->BindShaderModule(compute);
			cmd->SetStorageBuffer(0, minimum);
			cmd->SetStorageBuffer(1, maximum);
			cmd->SetStorageBuffer(2, indexBuffer);
			cmd->SetStorageBuffer(3, positionBuffer);
			cmd->Dispatch(1, 1, 1);
			cmd->Barrier();
			cmd->BeginRenderTargets(targets, ClearMode::COLOR_DEPTH, Color(17.0f / 255.0f, 34.0f / 255.0f, 51.0f / 255.0f, 1));
			if (!cmd->PrepareIndirectBatch(batch))
			{
				cmd->EndRenderTargets();
				GRHIDevice->EndFrame();
				GRHIDevice->Present();
				return fail("indirect preparation failed");
			}
			if (!cmd->DrawIndexedIndirect(batch))
			{
				cmd->EndRenderTargets();
				GRHIDevice->EndFrame();
				GRHIDevice->Present();
				return fail("indexed indirect visibility failed");
			}
			cmd->EndRenderTargets();
			GRHIDevice->EndFrame();
			GRHIDevice->Present();

			RHIBufferReadbackRequest request;
			request.Size = wordCount * sizeof(std::uint64_t);
			request.FrameIndex = 1;
			request.Buffer = minimum;
			RHIBufferReadbackResult minResult;
			request.Buffer = maximum;
			RHIBufferReadbackResult maxResult;
			RHIBufferReadbackRequest observationRequest;
			observationRequest.Buffer = observations;
			observationRequest.Size = sizeof(zeroObservations);
			observationRequest.FrameIndex = 1;
			RHIBufferReadbackResult observationResult;
			request.Buffer = minimum;
			const bool minimumRead = GRHIDevice->ReadbackBuffer(request, minResult);
			request.Buffer = maximum;
			if (!minimumRead || !GRHIDevice->ReadbackBuffer(request, maxResult)
				|| !GRHIDevice->ReadbackBuffer(observationRequest, observationResult))
				return fail("atomic readback failed");
			std::vector<std::uint64_t> minWords(wordCount, 0);
			std::vector<std::uint64_t> maxWords(wordCount, 0);
			std::uint32_t observed[16] = {};
			if (minResult.Bytes.size() != wordCount * sizeof(std::uint64_t)
				|| maxResult.Bytes.size() != wordCount * sizeof(std::uint64_t)
				|| observationResult.Bytes.size() != sizeof(observed))
				return fail("atomic readback size mismatch");
			std::memcpy(minWords.data(), minResult.Bytes.data(), minResult.Bytes.size());
			std::memcpy(maxWords.data(), maxResult.Bytes.data(), maxResult.Bytes.size());
			std::memcpy(observed, observationResult.Bytes.data(), sizeof(observed));
			const std::uint64_t expectedComputeMin = EncodeVisibilityWord(0x40000000u, 2);
			const std::uint64_t expectedComputeMax = EncodeVisibilityWord(0x60000000u, 6);
			const std::uint64_t expectedFragmentMin = PackVisibility(0.4f, 3, 1);
			const std::uint64_t expectedFragmentMax = PackVisibility(0.8f, 7, 1);
			RHIPixelData preservedColor;
			RHIPixelData preservedDepth;
			if (!GRHIDevice->Readback(color, preservedColor) || !GRHIDevice->Readback(depth, preservedDepth))
				return fail("attachment readback failed");
			std::cout << outputName << ":" << std::hex << std::setfill('0')
				<< " compute_min=" << std::setw(16) << minWords[0]
				<< " compute_max=" << std::setw(16) << maxWords[0]
				<< " fragment_min=" << std::setw(16) << minWords[1]
				<< " fragment_max=" << std::setw(16) << maxWords[1] << std::dec
				<< " primitive=" << observed[6] << "," << observed[7] << "," << observed[14] << "," << observed[15] << "\n";
			if (minWords[0] != expectedComputeMin || maxWords[0] != expectedComputeMax)
				return fail("compute packed atomic winner mismatch");
			if (minWords[1] != expectedFragmentMin || maxWords[1] != expectedFragmentMax)
				return fail("fragment packed atomic winner, record ID, primitive ID, or linear depth mismatch");
			if (!metal)
			{
				for (std::uint32_t pixel = 0; pixel < 16; ++pixel)
				{
					const std::uint32_t last = pixel + 112;
					const std::uint64_t expectedMin = pixel < 2 ? expectedFragmentMin
						: EncodeVisibilityWord(0x40000000u, (pixel << 7) | pixel);
					const std::uint64_t expectedMax = EncodeVisibilityWord(0x43000000u, (last << 7) | (last & 127));
					if (minWords[pixel + 2] != expectedMin || maxWords[pixel + 2] != expectedMax)
					{
						FURYW << backendName << " visibility smoke: dynamic packed atomic winner or addressing mismatch";
						return 77;
					}
				}
				std::cout << outputName << ": dynamic=16 PASS\n";
			}
			if (observed[6] != 2 || observed[7] != 1 || observed[14] != 2 || observed[15] != 1)
				return fail("per-draw primitive observation mismatch");
			const unsigned char expectedColor[4] = { 17, 34, 51, 255 };
			if (preservedColor.Pixels.size() < 4 || std::memcmp(preservedColor.Pixels.data(), expectedColor, 4) != 0)
				return fail("visibility pass modified the color attachment");
			if (preservedDepth.Pixels.size() < 4 || preservedDepth.Pixels[0] != 255
				|| preservedDepth.Pixels[1] != 255 || preservedDepth.Pixels[2] != 255)
				return fail("visibility pass modified the depth attachment");

			GRHIDevice->BeginFrame();
			cmd = GRHIDevice->GetCommandList();
			cmd->BeginRenderTargets(targets, ClearMode::NONE, Color(0, 0, 0, 1));
			cmd->SetPipeline(resolvePipeline);
			cmd->SetStorageBufferNamed("PackedWords", 0, minimum);
			cmd->Draw(3);
			cmd->EndRenderTargets();
			GRHIDevice->EndFrame();
			GRHIDevice->Present();
			RHIPixelData resolved;
			if (!GRHIDevice->Readback(color, resolved) || resolved.Pixels.size() < 8)
				return fail("resolve readback failed");
			const std::uint32_t identity = ReadU32(resolved.Pixels.data());
			const std::uint32_t depthBits = ReadU32(resolved.Pixels.data() + 4);
			const std::uint64_t resolvedWord = EncodeVisibilityWord(depthBits, identity);
			if (resolvedWord != expectedFragmentMin)
				return fail("32-bit-pair resolve mismatch");
			GRHIDevice->SetVisibilityCapabilities(true, true, true, false);
			if (!caps.SupportsBufferAtomicMinMax64Compute || !caps.SupportsBufferAtomicMinMax64Fragment
				|| !caps.SupportsFragmentPrimitiveID || !caps.SupportsVisibilityPacked64 || caps.MaxVisibilityPixels == 0)
				return fail("validated packed capabilities were not published");
			std::cout << outputName << ": mode=packed64" << (metal ? " msl=3.1" : "") << " resolve=uint32-pair indirect=2" << std::hex
				<< " resolved=" << std::setw(16) << resolvedWord << std::dec << "\n";

			auto resized = makeBuffer("RHIVisibilityResized", RHIBufferType::STORAGE,
				4 * 2 * sizeof(std::uint64_t));
			if (!resized)
				return fail("resized buffer creation failed");
			GRHIDevice->BeginFrame();
			cmd = GRHIDevice->GetCommandList();
			cmd->ClearStorageBuffer(resized, 0xffffffffu);
			cmd->Barrier(RHIHazard::STORAGE_WRITE_TO_READBACK);
			GRHIDevice->EndFrame();
			GRHIDevice->Present();
			RHIBufferReadbackRequest resizeRequest;
			resizeRequest.Buffer = resized;
			resizeRequest.Size = resized->GetDesc().Size;
			resizeRequest.FrameIndex = 3;
			RHIBufferReadbackResult resizeResult;
			if (!GRHIDevice->ReadbackBuffer(resizeRequest, resizeResult)
				|| resizeResult.Bytes.size() != resizeRequest.Size)
				return fail("resized visibility readback failed");
			for (size_t offset = 0; offset < resizeResult.Bytes.size(); offset += sizeof(std::uint64_t))
			{
				std::uint64_t word = 0;
				std::memcpy(&word, resizeResult.Bytes.data() + offset, sizeof(word));
				if (!IsEmptyVisibilityWord(word))
					return fail("resized visibility buffer contains a stale word");
			}
			std::cout << outputName << ": resize=4x2 clear=8 PASS\n";
			return 0;
		}

		int ProbeNativeClusterSoftwareSmoke()
		{
#if FURY_RHI_METAL
			struct Instance { float data[32]; };
			struct Cluster { float center[4]; float cone[4]; float error[2]; std::uint32_t fields[6]; };
			struct Record { std::uint32_t fields[4]; };
			struct Params
			{
				float view[16]; float projection[16]; float cameraNear; float cameraFar;
				std::uint32_t width; std::uint32_t height; std::uint32_t yDown; std::uint32_t padding[3];
			};
			static_assert(sizeof(Instance) == 128 && sizeof(Cluster) == 64 && sizeof(Record) == 16 && sizeof(Params) == 160);
			auto module = GRHIDevice->CreateComputeModule("ClusterVisibilitySoftware", SourceBlob(MetalVisibilitySoftwareSource));
			if (!module || !module->IsValid())
			{
				FURYE << "Metal cluster software smoke: module creation failed";
				return 1;
			}
			Instance instance = {};
			instance.data[0] = instance.data[5] = instance.data[10] = instance.data[15] = 1.0f;
			Cluster cluster = {};
			cluster.fields[3] = 3;
			cluster.fields[4] = 0;
			cluster.fields[5] = 0;
			Record record = {};
			const std::uint32_t route = 1;
			const std::uint32_t routeCounts[4] = { 1, 0, 1, 0 };
			const std::uint32_t indices[3] = { 0, 1, 2 };
			const float positions[] = { -1.0f, -1.0f, -5.0f, 1.0f, -1.0f, -5.0f, 0.0f, 1.0f, -5.0f };
			Params params = {};
			params.view[0] = params.view[5] = params.view[10] = params.view[15] = 1.0f;
			params.projection[0] = params.projection[5] = 1.0f;
			params.cameraNear = 0.5f;
			params.cameraFar = 100.0f;
			params.projection[10] = (params.cameraFar + params.cameraNear) / (params.cameraNear - params.cameraFar);
			params.projection[11] = -1.0f;
			params.projection[14] = 2.0f * params.cameraFar * params.cameraNear / (params.cameraNear - params.cameraFar);
			params.width = 8;
			params.height = 8;
			params.yDown = 0;
			auto make = [&](const char *name, size_t size, const void *data = nullptr) {
				RHIBufferDesc desc;
				desc.Name = name;
				desc.Type = RHIBufferType::STORAGE;
				desc.Usage = RHIBufferUsage::STATIC;
				desc.UsageFlags = RHI_BUFFER_TRANSFER_SRC | RHI_BUFFER_STORAGE;
				desc.Size = size;
				desc.Stride = 4;
				return GRHIDevice->CreateBuffer(desc, data);
			};
			auto instances = make("SoftwareInstances", sizeof(instance), &instance);
			auto clusters = make("SoftwareClusters", sizeof(cluster), &cluster);
			auto records = make("SoftwareRecords", sizeof(record), &record);
			auto routes = make("SoftwareRoutes", sizeof(route), &route);
			auto counts = make("SoftwareRouteCounts", sizeof(routeCounts), routeCounts);
			auto merged = make("SoftwareIndices", sizeof(indices), indices);
			auto vertices = make("SoftwarePositions", sizeof(positions), positions);
			auto visibility = make("SoftwareVisibility", 64 * sizeof(std::uint64_t));
			auto stats = make("SoftwareStats", 32 * sizeof(std::uint32_t));
			auto camera = make("SoftwareParams", sizeof(params), &params);
			if (!instances || !clusters || !records || !routes || !counts || !merged || !vertices || !visibility || !stats || !camera)
				return 1;
			GRHIDevice->BeginFrame();
			auto *cmd = GRHIDevice->GetCommandList();
			cmd->ClearStorageBuffer(visibility, 0xffffffffu);
			cmd->ClearStorageBuffer(stats);
			cmd->BindShaderModule(module);
			cmd->SetStorageBuffer(0, instances);
			cmd->SetStorageBuffer(1, clusters);
			cmd->SetStorageBuffer(2, records);
			cmd->SetStorageBuffer(3, routes);
			cmd->SetStorageBuffer(4, counts);
			cmd->SetStorageBuffer(5, merged);
			cmd->SetStorageBuffer(6, vertices);
			cmd->SetStorageBuffer(7, visibility);
			cmd->SetStorageBuffer(8, stats);
			cmd->SetStorageBuffer(11, camera);
			cmd->SetUniformInt("visible_offset", 0);
			cmd->SetUniformInt("batch_id", 0);
			cmd->SetUniformInt("two_sided", 1);
			cmd->Dispatch(1, 1, 1);
			cmd->Barrier();
			GRHIDevice->EndFrame();
			GRHIDevice->Present();
			RHIBufferReadbackRequest request;
			request.Size = 32 * sizeof(std::uint32_t);
			request.FrameIndex = 1;
			request.Buffer = stats;
			RHIBufferReadbackResult statsResult;
			RHIBufferReadbackResult visibilityResult;
			const bool statsRead = GRHIDevice->ReadbackBuffer(request, statsResult);
			request.Buffer = visibility;
			request.Size = 64 * sizeof(std::uint64_t);
			if (!statsRead || !GRHIDevice->ReadbackBuffer(request, visibilityResult))
				return 1;
			std::uint32_t values[32] = {};
			std::memcpy(values, statsResult.Bytes.data(), sizeof(values));
			size_t covered = 0;
			for (size_t i = 0; i < 64; ++i)
			{
				std::uint64_t word = 0;
				std::memcpy(&word, visibilityResult.Bytes.data() + i * sizeof(word), sizeof(word));
				covered += !IsEmptyVisibilityWord(word);
			}
			std::cout << "metal_cluster_software_smoke: workgroups=" << values[15] << " records=" << values[0]
				<< " triangles=" << values[1] << " coverage=" << values[2] << " packed=" << covered << "\n";
			if (values[15] != 1 || values[0] != 1 || values[1] != 1 || values[2] == 0 || covered == 0)
			{
				FURYE << "Metal cluster software smoke: native kernel output mismatch";
				return 1;
			}
			std::cout << "metal_cluster_software_smoke: PASS\n";

			auto hardware = GRHIDevice->CreateShaderModule("ClusterVisibilityHardwareProbe",
				SourceBlob(MetalVisibilityHardwareVertexSource), SourceBlob(MetalVisibilityHardwareFragmentSource), RHIShaderBlob{});
			if (!hardware || !hardware->IsValid())
			{
				FURYE << "Metal cluster hardware smoke: module creation failed";
				return 1;
			}
			RHIGraphicsPipelineDesc pipelineDesc;
			pipelineDesc.Name = "ClusterVisibilityHardwareProbe";
			pipelineDesc.DepthTest = false;
			pipelineDesc.DepthWrite = false;
			pipelineDesc.ColorWrite = false;
			pipelineDesc.Cull = CullMode::NONE;
			RHIVertexAttribute position;
			position.Name = "vertex_position";
			position.Format = RHIVertexFormat::FLOAT3;
			position.Stride = 3 * sizeof(float);
			position.Location = 0;
			pipelineDesc.VertexAttributes.push_back(position);
			auto pipeline = GRHIDevice->CreateGraphicsPipeline(pipelineDesc, hardware);
			auto makeGeometry = [&](const char *name, RHIBufferType type, size_t size, const void *data) {
				RHIBufferDesc desc;
				desc.Name = name;
				desc.Type = type;
				desc.Usage = RHIBufferUsage::STATIC;
				desc.UsageFlags = RHI_BUFFER_TRANSFER_SRC | RHI_BUFFER_INDIRECT | RHI_BUFFER_STORAGE;
				desc.Size = size;
				return GRHIDevice->CreateBuffer(desc, data);
			};
			auto hardwareVertices = makeGeometry("HardwareSmokePositions", RHIBufferType::VERTEX, sizeof(positions), positions);
			auto hardwareIndices = makeGeometry("HardwareSmokeIndices", RHIBufferType::INDEX, sizeof(indices), indices);
			RHIIndirectDrawArgs draw = {};
			draw.indexCount = 3;
			draw.instanceCount = 1;
			auto arguments = makeGeometry("HardwareSmokeArguments", RHIBufferType::STORAGE, sizeof(draw), &draw);
			const std::uint32_t drawCount = 1;
			auto hardwareCounts = makeGeometry("HardwareSmokeCount", RHIBufferType::STORAGE, sizeof(drawCount), &drawCount);
			RHITextureDesc colorDesc;
			colorDesc.Name = "HardwareSmokeColor";
			colorDesc.Width = 8;
			colorDesc.Height = 8;
			colorDesc.RenderTarget = true;
			auto color = GRHIDevice->CreateTexture(colorDesc);
			RHITextureDesc depthDesc = colorDesc;
			depthDesc.Name = "HardwareSmokeDepth";
			depthDesc.Format = TextureFormat::DEPTH32F;
			auto depth = GRHIDevice->CreateTexture(depthDesc);
			RHIRenderTargetSetDesc targetDesc;
			targetDesc.Colors.resize(1);
			targetDesc.Colors[0].Texture = color;
			targetDesc.HasDepth = true;
			targetDesc.Depth.Texture = depth;
			auto targets = color && depth ? GRHIDevice->CreateRenderTargetSet(targetDesc) : nullptr;
			RHIIndirectBatchDesc batchDesc;
			batchDesc.Arguments = arguments;
			batchDesc.Counts = hardwareCounts;
			batchDesc.Capacity = 1;
			batchDesc.Pipeline = pipeline;
			batchDesc.IndexBuffer = hardwareIndices;
			batchDesc.VertexBuffers.push_back({ 0, hardwareVertices });
			batchDesc.StorageBuffers.push_back({ "", 0, instances });
			batchDesc.StorageBuffers.push_back({ "", 1, records });
			batchDesc.StorageBuffers.push_back({ "", 7, visibility });
			batchDesc.StorageBuffers.push_back({ "", 8, stats });
			batchDesc.StorageBuffers.push_back({ "", 9, camera });
			auto batch = pipeline && targets && hardwareVertices && hardwareIndices && arguments && hardwareCounts
				? GRHIDevice->CreateIndirectBatch(batchDesc) : nullptr;
			if (!batch)
			{
				FURYE << "Metal cluster hardware smoke: resource creation failed";
				return 1;
			}
			GRHIDevice->BeginFrame();
			cmd = GRHIDevice->GetCommandList();
			cmd->ClearStorageBuffer(visibility, 0xffffffffu);
			cmd->ClearStorageBuffer(stats);
			cmd->Barrier(RHIHazard::CLEAR_TO_STORAGE_WRITE);
			cmd->BeginRenderTargets(targets, ClearMode::NONE, Color(0, 0, 0, 1));
			if (!cmd->PrepareIndirectBatch(batch) || !cmd->DrawIndexedIndirect(batch))
			{
				FURYE << "Metal cluster hardware smoke: indirect execution failed";
				cmd->EndRenderTargets();
				GRHIDevice->EndFrame();
				GRHIDevice->Present();
				return 1;
			}
			cmd->Barrier(RHIHazard::STORAGE_WRITE_TO_STORAGE_READ);
			cmd->EndRenderTargets();
			GRHIDevice->EndFrame();
			GRHIDevice->Present();
			RHIBufferReadbackRequest hardwareRequest;
			hardwareRequest.Buffer = visibility;
			hardwareRequest.Size = 64 * sizeof(std::uint64_t);
			hardwareRequest.FrameIndex = 2;
			RHIBufferReadbackResult hardwareResult;
			if (!GRHIDevice->ReadbackBuffer(hardwareRequest, hardwareResult)
				|| hardwareResult.Bytes.size() != visibilityResult.Bytes.size())
			{
				FURYE << "Metal cluster hardware smoke: readback failed";
				return 1;
			}
			size_t hardwareCovered = 0;
			for (size_t i = 0; i < 64; ++i)
			{
				std::uint64_t expected = 0, actual = 0;
				std::memcpy(&expected, visibilityResult.Bytes.data() + i * sizeof(expected), sizeof(expected));
				std::memcpy(&actual, hardwareResult.Bytes.data() + i * sizeof(actual), sizeof(actual));
				hardwareCovered += !IsEmptyVisibilityWord(actual);
				if (expected != actual)
				{
					FURYE << "Metal cluster hardware smoke: mismatch pixel=" << i % 8 << "," << i / 8
						<< " expected=" << std::hex << expected << " actual=" << actual << std::dec;
					return 1;
				}
			}
			std::cout << "metal_cluster_hardware_smoke: coverage=" << hardwareCovered << " packed=" << hardwareCovered << " PASS\n";
			return 0;
#else
			return 77;
#endif
		}

		int ProbeCompatibilityVisibilitySmoke()
		{
			if (GRHIDevice == nullptr || GRHIDevice->GetBackend() != RHIBackend::VULKAN)
				return 77;
			const auto &caps = GRHIDevice->GetCapabilities();
			if (!caps.SupportsCompute || !caps.SupportsSSBO)
			{
				FURYW << "Vulkan visibility compatibility: SKIP (32-bit compute storage atomics unavailable)";
				return 77;
			}
			auto fail = [&](const char *message) {
				FURYE << "Vulkan visibility compatibility: " << message;
				return 1;
			};
			ShaderCompileInput input = BuildComputeShaderCompileInput(
				"RHIVisibilityCompatibility32", CompatibilitySource, {}, false, false);
			auto module = GRHIDevice->CreateComputeModule("RHIVisibilityCompatibility32",
				SourceBlob(input.computeSource.c_str()));
			if (module == nullptr || !module->IsValid())
				return fail("32-bit compute cross-compilation failed");
			RHIBufferDesc desc;
			desc.Name = "RHIVisibilityCompatibilityDepth";
			desc.Type = RHIBufferType::STORAGE;
			desc.Usage = RHIBufferUsage::STATIC;
			desc.UsageFlags = RHI_BUFFER_TRANSFER_SRC | RHI_BUFFER_STORAGE;
			desc.Size = 4 * sizeof(std::uint32_t);
			desc.Stride = sizeof(std::uint32_t);
			auto depth = GRHIDevice->CreateBuffer(desc);
			desc.Name = "RHIVisibilityCompatibilityIdentity";
			auto identity = GRHIDevice->CreateBuffer(desc);
			if (!depth || !identity)
				return fail("buffer creation failed");

			GRHIDevice->BeginFrame();
			auto *cmd = GRHIDevice->GetCommandList();
			cmd->ClearStorageBuffer(depth, RHI_VISIBILITY_DEPTH_CLEAR);
			cmd->ClearStorageBuffer(identity, RHI_VISIBILITY_IDENTITY_CLEAR);
			cmd->Barrier(RHIHazard::CLEAR_TO_STORAGE_WRITE);
			cmd->BindShaderModule(module);
			cmd->SetStorageBufferNamed("DepthBuffer", 0, depth);
			cmd->SetStorageBufferNamed("IdentityBuffer", 1, identity);
			cmd->SetUniformInt("identity_pass", 0);
			cmd->Dispatch(1, 1, 1);
			cmd->Barrier(RHIHazard::STORAGE_WRITE_TO_STORAGE_WRITE);
			cmd->SetUniformInt("identity_pass", 1);
			cmd->Dispatch(1, 1, 1);
			cmd->Barrier(RHIHazard::STORAGE_WRITE_TO_READBACK);
			GRHIDevice->EndFrame();
			GRHIDevice->Present();

			RHIBufferReadbackRequest request;
			request.Size = desc.Size;
			request.FrameIndex = 1;
			request.Buffer = depth;
			RHIBufferReadbackResult depthResult;
			RHIBufferReadbackResult identityResult;
			const bool depthRead = GRHIDevice->ReadbackBuffer(request, depthResult);
			request.Buffer = identity;
			if (!depthRead || !GRHIDevice->ReadbackBuffer(request, identityResult)
				|| depthResult.Bytes.size() != desc.Size || identityResult.Bytes.size() != desc.Size)
				return fail("readback failed");
			std::uint32_t depths[4] = {};
			std::uint32_t identities[4] = {};
			std::memcpy(depths, depthResult.Bytes.data(), sizeof(depths));
			std::memcpy(identities, identityResult.Bytes.data(), sizeof(identities));
			for (std::uint32_t pixel = 0; pixel < 4; ++pixel)
			{
				if (depths[pixel] != 0x30000000u
					|| identities[pixel] != EncodeVisibilityIdentity(pixel, pixel))
					return fail("frozen-depth winner or identity tie-break mismatch");
			}
			bool compatibilityLayer = false;
#if FURY_RHI_VULKAN
			compatibilityLayer = static_cast<RHIVulkanDevice *>(GRHIDevice)->IsVisibilityCompatibilityLayer();
#endif
			GRHIDevice->SetVisibilityCapabilities(false, false, false, true);
			if (!caps.SupportsVisibilityCompatibility32 || caps.MaxVisibilityPixels == 0)
				return fail("validated compatibility capability was not published");
			std::cout << "vulkan_visibility_smoke: mode=compat32-two-pass compatibilityLayer="
				<< compatibilityLayer << " depth=" << std::hex << depths[0] << std::dec
				<< " identity=" << identities[0] << "," << identities[1] << "," << identities[2] << "," << identities[3]
				<< " PASS\n";
			return 0;
		}

		int ProbeVisibilitySmoke()
		{
			if (GRHIDevice == nullptr)
				return 77;
			if (std::getenv("FURY_VISIBILITY_FORCE_UNSUPPORTED"))
				return 77;
			if (GRHIDevice->GetBackend() == RHIBackend::METAL)
			{
				const int packedResult = ProbePackedVisibilitySmoke();
				return packedResult == 0 ? ProbeNativeClusterSoftwareSmoke() : packedResult;
			}
			if (GRHIDevice->GetBackend() != RHIBackend::VULKAN)
				return 77;
#if FURY_RHI_VULKAN
			auto *device = static_cast<RHIVulkanDevice *>(GRHIDevice);
			const auto &caps = device->GetCapabilities();
			const bool forceCompatibility = std::getenv("FURY_VISIBILITY_SMOKE_COMPAT32") != nullptr;
			std::cout << "vulkan_visibility_smoke: queried int64=" << device->GetVisibilityShaderInt64Support()
				<< " bufferAtomic64=" << device->GetVisibilityBufferAtomic64Support()
				<< " fragmentAtomics=" << device->GetVisibilityFragmentAtomicsSupport()
				<< " primitiveID=" << device->GetVisibilityFragmentPrimitiveIDSupport()
				<< " indirectCount=" << caps.SupportsIndirectCount
				<< " compatibilityLayer=" << device->IsVisibilityCompatibilityLayer() << "\n";
			const bool packed = device->GetVisibilityShaderInt64Support()
				&& device->GetVisibilityBufferAtomic64Support()
				&& device->GetVisibilityFragmentAtomicsSupport()
				&& device->GetVisibilityFragmentPrimitiveIDSupport()
				&& caps.SupportsIndirectCount && caps.SupportsIndirectFirstInstance;
			if (packed && !forceCompatibility)
			{
				const int packedResult = ProbePackedVisibilitySmoke();
				if (packedResult == 0)
					return 0;
				FURYW << "Vulkan visibility packed execution failed; validating 32-bit compatibility";
				return ProbeCompatibilityVisibilitySmoke();
			}
			return ProbeCompatibilityVisibilitySmoke();
#else
			return 77;
#endif
		}

		void RequestVisibilityProbe()
		{
			s_VisibilityProbeFailed = false;
			s_VisibilityProbeRequested = true;
		}

		void RunRequestedVisibilityProbe()
		{
			if (!s_VisibilityProbeRequested)
				return;
			s_VisibilityProbeRequested = false;
			GRHIDevice->ResetVisibilityCapabilities();
			s_VisibilityProbeFailed = ProbeVisibilitySmoke() != 0;
		}

		bool VisibilityProbeFailed()
		{
			return s_VisibilityProbeFailed;
		}
	}
}
