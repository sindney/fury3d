#include "Fury/RHI/WebGPU/RHIWebGPUDevice.h"

#include <iostream>
#include <vector>

#include "Fury/Log.h"
#include "Fury/ThreadUtil.h"
#include "Fury/Platform/PlatformWindow.h"
#include "Fury/RHI/RHIBackend.h"
#include "Fury/RHI/RHICommandList.h"
#include "Fury/RHI/WebGPU/WebGPUCommandList.h"
#include "Fury/RHI/WebGPU/WebGPUGraphicsPipeline.h"
#include "Fury/ShaderCache.h"

namespace fury
{
	namespace
	{
		struct Vertex
		{
			float Position[2];
			float Color[4];
			float UV[2];
		};
		static_assert(sizeof(Vertex) == 32, "UI vertex layout");

		RHIShaderModuleRef LoadGameUI(RHIDevice& device)
		{
			std::string source, error;
			if (!LoadShaderSource("Resource/Shader/GameUI.glsl", source, error)) return nullptr;
			RHIShaderBlob vertex, fragment;
			const std::string vs = BuildShaderStageSource(source, "VERTEX_SHADER", {}, false, WITH_DBG_OVERLAY != 0);
			const std::string fs = BuildShaderStageSource(source, "FRAGMENT_SHADER", {}, false, WITH_DBG_OVERLAY != 0);
			vertex.Data.assign(vs.begin(), vs.end());
			fragment.Data.assign(fs.begin(), fs.end());
			vertex.IsSource = fragment.IsSource = true;
			return device.CreateShaderModule("Resource/Shader/GameUI.glsl", vertex, fragment, {});
		}

		void SetGeometry(RHICommandList& cmd, const RHIBufferRef& buffer)
		{
			RHIMeshGeometryDesc desc;
			desc.MeshName = "webgpu-ui-quad";
			desc.ChannelCount = 3;
			desc.Channels[0].Name = "inPos";
			desc.Channels[0].Attrib = 0;
			desc.Channels[0].Buffer = buffer;
			desc.Channels[0].Components = 2;
			desc.Channels[0].Empty = false;
			desc.Channels[1].Name = "inColor";
			desc.Channels[1].Attrib = 1;
			desc.Channels[1].Buffer = buffer;
			desc.Channels[1].Components = 4;
			desc.Channels[1].Empty = false;
			desc.Channels[2].Name = "inUV";
			desc.Channels[2].Attrib = 2;
			desc.Channels[2].Buffer = buffer;
			desc.Channels[2].Components = 2;
			desc.Channels[2].Empty = false;
			cmd.SetMeshGeometry(desc);
		}

		bool RunInstanceSmoke(RHIDevice& device)
		{
			std::string source, error;
			if (!LoadShaderSource("Resource/Shader/Lambert/GBuffer.glsl", source, error)) return false;
			const auto input = BuildShaderCompileInput("gbuffer_shader_instanced", source,
				{ "STATIC_MESH", "INSTANCED", "PBR" }, false, WITH_DBG_OVERLAY != 0);
			RHIShaderBlob vertex, fragment;
			vertex.Data.assign(input.vertexSource.begin(), input.vertexSource.end());
			fragment.Data.assign(input.fragmentSource.begin(), input.fragmentSource.end());
			vertex.IsSource = fragment.IsSource = true;
			vertex.Defines = fragment.Defines = input.defines;
			auto module = device.CreateShaderModule(input.name, vertex, fragment, {});
			RHIGraphicsPipelineDesc pipelineDesc;
			pipelineDesc.Name = "webgpu-instance-pipeline";
			pipelineDesc.DepthTest = false;
			pipelineDesc.DepthWrite = false;
			pipelineDesc.Cull = CullMode::NONE;
			auto pipeline = device.CreateGraphicsPipeline(pipelineDesc, module);
			const float positions[] = {
				-0.25f, -0.25f, 0.0f, 0.25f, -0.25f, 0.0f, -0.25f, 0.25f, 0.0f,
				-0.25f, 0.25f, 0.0f, 0.25f, -0.25f, 0.0f, 0.25f, 0.25f, 0.0f };
			RHIBufferDesc bufferDesc;
			bufferDesc.Name = "webgpu-instance-positions";
			bufferDesc.Size = sizeof(positions);
			bufferDesc.Stride = 12;
			auto positionBuffer = device.CreateBuffer(bufferDesc, positions);
			float matrices[32] = {};
			for (int instance = 0; instance < 2; ++instance)
			{
				float* matrix = matrices + instance * 16;
				matrix[0] = matrix[5] = matrix[10] = matrix[15] = 1.0f;
				matrix[12] = instance == 0 ? -0.5f : 0.5f;
			}
			bufferDesc.Name = "webgpu-instance-matrices";
			bufferDesc.Size = sizeof(matrices);
			bufferDesc.Stride = 64;
			auto instanceBuffer = device.CreateBuffer(bufferDesc, matrices);
			RHITextureDesc targetDesc;
			targetDesc.Name = "webgpu-instance-normal";
			targetDesc.Width = targetDesc.Height = 64;
			auto normalTarget = device.CreateTexture(targetDesc);
			targetDesc.Name = "webgpu-instance-diffuse";
			auto diffuseTarget = device.CreateTexture(targetDesc);
			targetDesc.Name = "webgpu-instance-depth";
			targetDesc.Format = TextureFormat::DEPTH24;
			auto depthTarget = device.CreateTexture(targetDesc);
			RHIRenderTargetSetDesc targetSetDesc;
			targetSetDesc.Colors.push_back({ normalTarget, 0, -1, -1 });
			targetSetDesc.Colors.push_back({ diffuseTarget, 0, -1, -1 });
			targetSetDesc.HasDepth = true;
			targetSetDesc.Depth = { depthTarget, 0, -1, -1 };
			auto targets = device.CreateRenderTargetSet(targetSetDesc);
			RHITextureDesc whiteDesc;
			whiteDesc.Name = "webgpu-instance-white";
			whiteDesc.Width = whiteDesc.Height = 1;
			auto white = device.CreateTexture(whiteDesc);
			const unsigned char pixel[] = { 255, 255, 255, 255 };
			device.UpdateTexture(white, pixel, sizeof(pixel));
			if (module == nullptr || pipeline == nullptr || positionBuffer == nullptr || instanceBuffer == nullptr
				|| targets == nullptr || white == nullptr) return false;

			auto* cmd = device.GetCommandList();
			device.BeginFrame();
			cmd->BeginRenderTargets(targets, ClearMode::COLOR, Color(0, 0, 0, 1));
			cmd->SetPipeline(pipeline);
			RHIMeshGeometryDesc geometry;
			geometry.MeshName = "webgpu-instance-quad";
			geometry.ChannelCount = 4;
			const char* channelNames[] = { "vertex_position", "vertex_normal", "vertex_tangent", "vertex_uv" };
			const int components[] = { 3, 3, 3, 2 };
			for (int i = 0; i < 4; ++i)
			{
				geometry.Channels[i].Name = channelNames[i];
				geometry.Channels[i].Attrib = module->ResolveAttribLocation(channelNames[i]);
				geometry.Channels[i].Components = components[i];
			}
			geometry.Channels[0].Buffer = positionBuffer;
			geometry.Channels[0].Empty = false;
			cmd->SetMeshGeometry(geometry);
			const char* rows[] = { "instance_row0", "instance_row1", "instance_row2", "instance_row3" };
			cmd->SetInstanceMatrixStream(instanceBuffer, rows);
			const float identity[] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
			cmd->SetUniformMatrix("projection_matrix", identity);
			cmd->SetUniformMatrix("invert_view_matrix", identity);
			cmd->SetUniformFloat("diffuse_factor", 1.0f);
			cmd->SetUniformInt("normal_texture_valid", 0);
			cmd->SetTexture("diffuse_texture", white);
			cmd->DrawInstanced(6, 2);
			cmd->EndRenderTargets();
			device.EndFrame();
			RHIPixelData readback;
			if (!device.Readback(diffuseTarget, readback) || readback.Pixels.size() != 64 * 64 * 4) return false;
			const size_t left = (32 * 64 + 16) * 4;
			const size_t right = (32 * 64 + 48) * 4;
			for (int channel = 0; channel < 3; ++channel)
				if (readback.Pixels[left + channel] != 255 || readback.Pixels[right + channel] != 255) return false;
			return true;
		}
	}

	int RunWebGPUDrawSmoke(PlatformWindow& window)
	{
		ThreadUtil::Initialize(0);
		ThreadUtil::Instance()->SetMainThread();
		Log<0>::Initialize(LogLevel::DBUG, nullptr, true, Formatter::Simple, false);
		RHIWindowInfo info;
		info.NativeWindow = window.GetNativeWindowDesc();
		info.LogicalSize = window.GetSize();
		info.DrawableSize = window.GetDrawableSize();
		info.DisplayScale = window.GetDisplayScale();
		RHIDevice* device = RHI::CreateDevice(RHIBackend::WEBGPU, info);
		if (device == nullptr) return 1;
		auto module = LoadGameUI(*device);
		RHIGraphicsPipelineDesc pipelineDesc;
		pipelineDesc.Name = "webgpu-ui-pipeline";
		pipelineDesc.DepthTest = false;
		pipelineDesc.DepthWrite = false;
		pipelineDesc.Cull = CullMode::NONE;
		const RHIVertexFormat formats[] = { RHIVertexFormat::FLOAT2, RHIVertexFormat::FLOAT4, RHIVertexFormat::FLOAT2 };
		const unsigned int offsets[] = { 0, 8, 24 };
		const char* names[] = { "inPos", "inColor", "inUV" };
		for (int i = 0; i < 3; ++i)
		{
			RHIVertexAttribute attribute;
			attribute.Name = names[i];
			attribute.Format = formats[i];
			attribute.Location = i;
			attribute.Offset = offsets[i];
			attribute.Stride = sizeof(Vertex);
			pipelineDesc.VertexAttributes.push_back(attribute);
		}
		auto pipeline = device->CreateGraphicsPipeline(pipelineDesc, module);
		RHICommandList* cmd = device->GetCommandList();
		const Vertex red[] = {
			{ { 0, 0 }, { 1, 0, 0, 1 }, { 0, 0 } }, { { 64, 0 }, { 1, 0, 0, 1 }, { 1, 0 } },
			{ { 0, 64 }, { 1, 0, 0, 1 }, { 0, 1 } }, { { 0, 64 }, { 1, 0, 0, 1 }, { 0, 1 } },
			{ { 64, 0 }, { 1, 0, 0, 1 }, { 1, 0 } }, { { 64, 64 }, { 1, 0, 0, 1 }, { 1, 1 } } };
		Vertex green[6];
		for (int i = 0; i < 6; ++i)
		{
			green[i] = red[i];
			green[i].Color[0] = 0.0f; green[i].Color[1] = 1.0f;
		}
		RHIBufferDesc bufferDesc;
		bufferDesc.Name = "ui-dynamic-vbo";
		bufferDesc.Type = RHIBufferType::VERTEX;
		bufferDesc.Usage = RHIBufferUsage::DYNAMIC;
		bufferDesc.Size = sizeof(red);
		bufferDesc.Stride = sizeof(Vertex);
		auto vertices = device->CreateBuffer(bufferDesc, red);
		const uint16_t indices[] = { 0, 1, 2, 3, 4, 5 };
		RHIBufferDesc indexDesc;
		indexDesc.Name = "ui-dynamic-ibo";
		indexDesc.Type = RHIBufferType::INDEX;
		indexDesc.Usage = RHIBufferUsage::DYNAMIC;
		indexDesc.Size = sizeof(indices);
		indexDesc.Index32 = false;
		auto indexBuffer = device->CreateBuffer(indexDesc, indices);
		RHITextureDesc targetDesc;
		targetDesc.Name = "draw-target";
		targetDesc.Width = targetDesc.Height = 64;
		targetDesc.Format = TextureFormat::RGBA8;
		targetDesc.RenderTarget = true;
		auto target = device->CreateTexture(targetDesc);
		RHIRenderTargetSetDesc targetSetDesc;
		targetSetDesc.Colors.push_back({ target, 0, -1, -1 });
		auto targetSet = device->CreateRenderTargetSet(targetSetDesc);
		bool valid = module != nullptr && pipeline != nullptr && cmd != nullptr && vertices != nullptr
			&& indexBuffer != nullptr && targetSet != nullptr;

		device->BeginFrame();
		cmd->BeginRenderTargets(targetSet, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(pipeline);
		SetGeometry(*cmd, vertices);
		cmd->SetIndexBuffer(indexBuffer);
		cmd->SetUniformFloat("uViewport", 64.0f, 64.0f);
		cmd->SetUniformFloat("uTranslate", 0.0f, 0.0f);
		cmd->SetUniformInt("uUseTexture", 0);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetUniformFloat("uTranslate", -32.0f, 0.0f);
		cmd->DrawIndexed(6);
		device->UpdateBuffer(vertices, green, sizeof(green));
		SetGeometry(*cmd, vertices);
		cmd->SetScissor(true, 32, 0, 32, 64);
		cmd->SetUniformFloat("uTranslate", 32.0f, 0.0f);
		cmd->DrawIndexed(6);
		cmd->EndRenderTargets();
		device->EndFrame();
		RHIPixelData offscreen;
		const bool offscreenRead = device->Readback(target, offscreen);
		bool offscreenValid = valid && offscreenRead && offscreen.Pixels.size() == 64 * 64 * 4;
		const size_t left = (32 * 64 + 16) * 4;
		const size_t right = (32 * 64 + 48) * 4;
		if (offscreenValid)
			offscreenValid = offscreen.Pixels[left] == 255 && offscreen.Pixels[left + 1] == 0
				&& offscreen.Pixels[right] == 0 && offscreen.Pixels[right + 1] == 255;
		valid = valid && offscreenValid;
		device->BeginFrame();
		cmd->BeginBackbuffer(64, 64, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(pipeline);
		cmd->SetVertexBuffer(vertices);
		cmd->SetIndexBuffer(indexBuffer);
		cmd->SetUniformFloat("uViewport", 64.0f, 64.0f);
		cmd->SetUniformFloat("uTranslate", 0.0f, 0.0f);
		cmd->SetUniformInt("uUseTexture", 0);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->DrawIndexed(6);
		cmd->EndRenderTargets();
		device->EndFrame();
		RHIPixelData backbuffer;
		const bool backbufferRead = device->ReadbackBackbuffer(backbuffer);
		const bool backbufferValid = backbufferRead && backbuffer.Pixels.size() >= 4
			&& backbuffer.Pixels[0] == 0 && backbuffer.Pixels[1] == 255;
		valid = valid && backbufferValid;
		device->Present();
		RHIPixelData presented;
		const bool presentedRead = device->ReadbackBackbuffer(presented);
		const bool presentedValid = presentedRead && backbufferValid
			&& presented.Pixels == backbuffer.Pixels;
		valid = valid && presentedValid;
		const bool instanceValid = RunInstanceSmoke(*device);
		auto& context = static_cast<RHIWebGPUDevice*>(device)->GetContext();
		webgpu::WaitForQueue(context);
		valid = valid && instanceValid && !webgpu::HasErrors(context);
		std::cout << "webgpu-draw-smoke: offscreen=" << offscreenValid
			<< " backbuffer=" << backbufferValid << " presented=" << presentedValid
			<< " instanced=" << instanceValid
			<< " validation_errors=" << (webgpu::HasErrors(context) ? 1 : 0) << (valid ? " PASS\n" : " FAIL\n");
		if (!offscreenValid && offscreen.Pixels.size() == 64 * 64 * 4)
			std::cout << "offscreen left=" << static_cast<unsigned int>(offscreen.Pixels[left]) << ","
				<< static_cast<unsigned int>(offscreen.Pixels[left + 1]) << " right="
				<< static_cast<unsigned int>(offscreen.Pixels[right]) << ","
				<< static_cast<unsigned int>(offscreen.Pixels[right + 1]) << "\n";
		if (!backbufferValid && backbuffer.Pixels.size() >= 4)
			std::cout << "backbuffer rgba=" << static_cast<unsigned int>(backbuffer.Pixels[0]) << ","
				<< static_cast<unsigned int>(backbuffer.Pixels[1]) << ","
				<< static_cast<unsigned int>(backbuffer.Pixels[2]) << ","
				<< static_cast<unsigned int>(backbuffer.Pixels[3]) << "\n";
		if (webgpu::HasErrors(context)) std::cerr << webgpu::ErrorText(context) << "\n";
		targetSet.reset();
		target.reset();
		targetSetDesc.Colors.clear();
		targetSetDesc.Depth.Texture.reset();
		vertices.reset();
		indexBuffer.reset();
		pipeline.reset();
		module.reset();
		RHI::DestroyDevice();
		return valid ? 0 : 1;
	}
}
