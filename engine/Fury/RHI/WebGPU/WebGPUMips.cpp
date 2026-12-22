#include "Fury/RHI/WebGPU/WebGPUResources.h"

#include <algorithm>
#include <string>
#include <vector>

#include "Fury/Log.h"
#include "Fury/RHI/WebGPU/WebGPUEnumMap.h"

namespace fury
{
	namespace
	{
		struct MipParams
		{
			int Layer = 0;
			float Slice = 0.0f;
			float Level = 0.0f;
			float Padding = 0.0f;
		};

		bool IsDepthFormat(TextureFormat format)
		{
			return format == TextureFormat::DEPTH16 || format == TextureFormat::DEPTH24
				|| format == TextureFormat::DEPTH32F || format == TextureFormat::DEPTH32F_STENCIL8
				|| format == TextureFormat::DEPTH24_STENCIL8;
		}

		WGPUShaderModule CreateMipModule(webgpu::WgpuContext& context, const RHITextureDesc& desc)
		{
			const bool array = desc.Type == TextureType::TEXTURE_2D_ARRAY || desc.Type == TextureType::TEXTURE_CUBE_MAP;
			const bool volume = desc.Type == TextureType::TEXTURE_3D;
			std::string textureType = "texture_2d<f32>";
			std::string coordinate = "input.uv";
			if (array)
			{
				textureType = "texture_2d_array<f32>";
				coordinate = "input.uv, params.layer";
			}
			else if (volume)
			{
				textureType = "texture_3d<f32>";
				coordinate = "vec3f(input.uv, params.slice)";
			}
			const std::string source = R"(
				struct Params { layer: i32, slice: f32, level: f32, padding: f32 };
				@group(0) @binding(0) var<uniform> params: Params;
				@group(0) @binding(1) var sourceTexture: )" + textureType + R"(;
				@group(0) @binding(2) var sourceSampler: sampler;
				struct VertexOutput {
					@builtin(position) position: vec4f,
					@location(0) uv: vec2f,
				};
				@vertex fn vs(@builtin(vertex_index) index: u32) -> VertexOutput {
					var positions = array<vec2f, 3>(vec2f(-1.0, -1.0), vec2f(3.0, -1.0), vec2f(-1.0, 3.0));
					var output: VertexOutput;
					output.position = vec4f(positions[index], 0.0, 1.0);
					output.uv = positions[index] * 0.5 + vec2f(0.5);
					return output;
				}
				@fragment fn fs(input: VertexOutput) -> @location(0) vec4f {
					return textureSampleLevel(sourceTexture, sourceSampler, )" + coordinate + R"(, params.level);
				}
			)";
			WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
			wgsl.code = { source.data(), source.size() };
			WGPUShaderModuleDescriptor descW = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
			descW.nextInChain = &wgsl.chain;
			return wgpuDeviceCreateShaderModule(context.Device, &descW);
		}

		WGPUBuffer CreateParamsBuffer(webgpu::WgpuContext& context, const MipParams& params)
		{
			WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
			desc.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
			desc.size = sizeof(params);
			WGPUBuffer buffer = wgpuDeviceCreateBuffer(context.Device, &desc);
			if (buffer != nullptr) wgpuQueueWriteBuffer(context.Queue, buffer, 0, &params, sizeof(params));
			return buffer;
		}
	}

	bool GenerateMipmaps(webgpu::WgpuContext& context, WebGPUTexture& texture)
	{
		const auto& desc = texture.GetDesc();
		if (desc.MipLevels <= 1) return true;
		if (desc.Type == TextureType::TEXTURE_1D || WebGPUEnumMap::IsCompressed(desc.Format)
			|| desc.Format == TextureFormat::R32UI || IsDepthFormat(desc.Format))
		{
			FURYW << desc.Name << ": WebGPU graphics mip generation is unsupported for this format/type";
			return false;
		}
		const unsigned int baseSlices = desc.Type == TextureType::TEXTURE_2D ? 1 : static_cast<unsigned int>(desc.Depth);
		if (baseSlices == 0) return false;
		WGPUShaderModule module = CreateMipModule(context, desc);
		WGPUBindGroupLayoutEntry entries[3] = {
			WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT };
		entries[0].binding = 0;
		entries[0].visibility = WGPUShaderStage_Fragment;
		entries[0].buffer.type = WGPUBufferBindingType_Uniform;
		entries[0].buffer.minBindingSize = sizeof(MipParams);
		entries[1].binding = 1;
		entries[1].visibility = WGPUShaderStage_Fragment;
		entries[1].texture.sampleType = desc.Format == TextureFormat::R32F
			? WGPUTextureSampleType_UnfilterableFloat : WGPUTextureSampleType_Float;
		entries[1].texture.viewDimension = WebGPUEnumMap::TextureViewDimension(desc.Type);
		entries[2].binding = 2;
		entries[2].visibility = WGPUShaderStage_Fragment;
		entries[2].sampler.type = desc.Format == TextureFormat::R32F
			? WGPUSamplerBindingType_NonFiltering : WGPUSamplerBindingType_Filtering;
		WGPUBindGroupLayoutDescriptor layoutDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
		layoutDesc.entryCount = 3;
		layoutDesc.entries = entries;
		WGPUBindGroupLayout layout = wgpuDeviceCreateBindGroupLayout(context.Device, &layoutDesc);
		WGPUPipelineLayoutDescriptor pipelineLayoutDesc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
		pipelineLayoutDesc.bindGroupLayoutCount = 1;
		pipelineLayoutDesc.bindGroupLayouts = &layout;
		WGPUPipelineLayout pipelineLayout = wgpuDeviceCreatePipelineLayout(context.Device, &pipelineLayoutDesc);
		WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
		target.format = WebGPUEnumMap::TextureFormat(desc.Format);
		WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
		fragment.module = module;
		fragment.entryPoint = { "fs", 2 };
		fragment.targetCount = 1;
		fragment.targets = &target;
		WGPURenderPipelineDescriptor pipelineDesc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
		pipelineDesc.layout = pipelineLayout;
		pipelineDesc.vertex.module = module;
		pipelineDesc.vertex.entryPoint = { "vs", 2 };
		pipelineDesc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
		pipelineDesc.primitive.cullMode = WGPUCullMode_None;
		pipelineDesc.fragment = &fragment;
		WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(context.Device, &pipelineDesc);
		if (module == nullptr || layout == nullptr || pipelineLayout == nullptr || pipeline == nullptr)
			return false;

		const uint64_t serial = context.SubmittedSerial + 1;
		WGPUCommandEncoder encoder = context.FrameEncoder;
		WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
		if (encoder == nullptr) encoder = wgpuDeviceCreateCommandEncoder(context.Device, &encoderDesc);
		bool valid = true;
		for (int mip = 1; mip < desc.MipLevels && valid; ++mip)
		{
			const unsigned int slices = desc.Type == TextureType::TEXTURE_3D
				? std::max(1, desc.Depth >> mip) : baseSlices;
			for (unsigned int slice = 0; slice < slices; ++slice)
			{
				WGPUTextureView sourceView = texture.CreateView(mip - 1, -1);
				WGPUTextureView targetView = texture.CreateView(mip, desc.Type == TextureType::TEXTURE_3D ? -1 : static_cast<int>(slice));
				MipParams params;
				params.Layer = static_cast<int>(slice);
				params.Slice = (static_cast<float>(slice) + 0.5f) / static_cast<float>(slices);
				params.Level = static_cast<float>(mip - 1);
				WGPUBuffer paramsBuffer = CreateParamsBuffer(context, params);
				WGPUBindGroupEntry bindings[3] = {
					WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT };
				bindings[0].binding = 0;
				bindings[0].buffer = paramsBuffer;
				bindings[0].size = sizeof(MipParams);
				bindings[1].binding = 1;
				bindings[1].textureView = sourceView;
				bindings[2].binding = 2;
				bindings[2].sampler = texture.GetSampler();
				WGPUBindGroupDescriptor groupDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
				groupDesc.layout = layout;
				groupDesc.entryCount = 3;
				groupDesc.entries = bindings;
				WGPUBindGroup group = wgpuDeviceCreateBindGroup(context.Device, &groupDesc);
				WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
				color.view = targetView;
				color.depthSlice = desc.Type == TextureType::TEXTURE_3D ? slice : WGPU_DEPTH_SLICE_UNDEFINED;
				color.loadOp = WGPULoadOp_Clear;
				color.storeOp = WGPUStoreOp_Store;
				WGPURenderPassDescriptor passDesc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
				passDesc.colorAttachmentCount = 1;
				passDesc.colorAttachments = &color;
				WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &passDesc);
				wgpuRenderPassEncoderSetPipeline(pass, pipeline);
				wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
				wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
				wgpuRenderPassEncoderEnd(pass);
				wgpuRenderPassEncoderRelease(pass);
				webgpu::DeferRetirement(context, serial, [sourceView, targetView, paramsBuffer, group]() {
					if (sourceView != nullptr) wgpuTextureViewRelease(sourceView);
					if (targetView != nullptr) wgpuTextureViewRelease(targetView);
					if (paramsBuffer != nullptr)
					{
						wgpuBufferDestroy(paramsBuffer);
						wgpuBufferRelease(paramsBuffer);
					}
					if (group != nullptr) wgpuBindGroupRelease(group);
				});
			}
		}
		if (context.FrameEncoder == nullptr)
		{
			valid = webgpu::SubmitCommands(context, encoder) && valid;
			wgpuCommandEncoderRelease(encoder);
		}
		webgpu::DeferRetirement(context, serial, [module, layout, pipelineLayout, pipeline]() {
			if (module != nullptr) wgpuShaderModuleRelease(module);
			if (layout != nullptr) wgpuBindGroupLayoutRelease(layout);
			if (pipelineLayout != nullptr) wgpuPipelineLayoutRelease(pipelineLayout);
			if (pipeline != nullptr) wgpuRenderPipelineRelease(pipeline);
		});
		return valid;
	}
}
