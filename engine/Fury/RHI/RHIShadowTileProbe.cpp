#include "Fury/RHI/RHIBackend.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "Fury/Log.h"
#include "Fury/RHI/RHICommandList.h"
#include "Fury/ShaderCache.h"

#if FURY_RHI_WEBGPU
#include "Fury/RHI/WebGPU/RHIWebGPUDevice.h"
#include "Fury/RHI/WebGPU/ShadowTileProbeShader.h"
#include "Fury/RHI/WebGPU/WebGPUShaderModule.h"
#endif

namespace fury
{
	namespace RHI
	{
		namespace
		{
			const int kAtlasWidth = 96;
			const int kAtlasHeight = 64;
			const int kGutter = 2;
			const float kTolerance = 0.004f;
			const float kRampBase = 0.1f;
			const float kRampScale = 0.8f;

			struct TileRect
			{
				int X = 0;

				int Y = 0;

				int W = 0;

				int H = 0;

				bool Contains(int x, int y) const
				{
					return x >= X && y >= Y && x < X + W && y < Y + H;
				}
			};

			const char *const kDepthShader = R"GLSL(#version 330
#ifdef VERTEX_SHADER
layout(location = 0) in vec3 vertex_position;
uniform vec4 u_clip;
out vec2 v_clip;
void main()
{
	v_clip = vertex_position.xy * u_clip.zw + u_clip.xy;
	gl_Position = vec4(v_clip, 0.0, 1.0);
}
#elif defined(FRAGMENT_SHADER)
uniform vec4 u_depth;
uniform float u_mode;
in vec2 v_clip;
void main()
{
	vec2 t = v_clip * 0.5 + 0.5;
	float depth = u_depth.x;
	if (u_mode > 1.5)
		depth = u_depth.y + u_depth.z * t.y;
	else if (u_mode > 0.5)
		depth = u_depth.y + u_depth.z * t.x;
	gl_FragDepth = depth;
}
#endif
)GLSL";

			const char *const kVisualizeShader = R"GLSL(#version 330
#ifdef VERTEX_SHADER
layout(location = 0) in vec3 vertex_position;
void main()
{
	gl_Position = vec4(vertex_position.xy, 0.0, 1.0);
}
#elif defined(FRAGMENT_SHADER)
uniform sampler2D u_depth_texture;
layout(location = 0) out vec4 fragment_output;
void main()
{
	float d = clamp(texelFetch(u_depth_texture, ivec2(gl_FragCoord.xy), 0).r, 0.0, 1.0);
	float scaled = d * 65535.0;
	float hi = floor(scaled / 256.0);
	float lo = floor(scaled - hi * 256.0);
	fragment_output = vec4(hi / 255.0, lo / 255.0, 0.0, 1.0);
}
#endif
)GLSL";

			struct TileProbe
			{
				RHITextureRef DepthTexture;

				RHIRenderTargetSetRef DepthTargets;

				RHITextureRef ColorTexture;

				RHIRenderTargetSetRef ColorTargets;

				RHIGraphicsPipelineRef PatternPipeline;

				RHIGraphicsPipelineRef ClearPipeline;

				RHIGraphicsPipelineRef VisualizePipeline;

				RHIBufferRef QuadBuffer;

				RHIMeshGeometryDesc Geometry;

				// Depth of every atlas texel, indexed [row * kAtlasWidth + column].
				std::vector<float> Values;

				int Failures = 0;

				std::string Error;

				bool Initialize();

				bool Run(const std::function<void(RHICommandList *)> &depthPhase);

				void DrawQuad(RHICommandList *cmd, const TileRect &viewport, const TileRect &scissor,
					const float clip[4], float depth, float mode);

				void DrawTileClear(RHICommandList *cmd, const TileRect &viewport, const TileRect &scissor);

				bool Expect(int x, int y, float expected, const char *label);

				bool ExpectRect(const TileRect &rect, float expected, const char *label);

				bool ExpectOutside(const std::vector<TileRect> &rects, float expected, const char *label);

				// Bilinear fetch at tile-local UV with the footprint clamped to
				// the tile's rendered rect (sampled tile plus gutter).
				float FetchTile(const TileRect &tile, float u, float v) const;

				bool Passed(const char *name) const;
			};

			bool TileProbe::Initialize()
			{
				RHIDevice *device = GRHIDevice;
				if (device == nullptr)
				{
					Error = "no active device";
					return false;
				}

				RHITextureDesc depthDesc;
				depthDesc.Name = "RHIShadowTileProbeDepth";
				depthDesc.Width = kAtlasWidth;
				depthDesc.Height = kAtlasHeight;
				depthDesc.Format = TextureFormat::DEPTH24;
				depthDesc.RenderTarget = true;
				depthDesc.Sampler.Filter = FilterMode::NEAREST;
				depthDesc.Sampler.Wrap = WrapMode::CLAMP_TO_EDGE;
				DepthTexture = device->CreateTexture(depthDesc);
				if (DepthTexture == nullptr)
				{
					Error = "depth texture creation failed";
					return false;
				}

				RHIRenderTargetSetDesc depthTargetDesc;
				depthTargetDesc.Depth.Texture = DepthTexture;
				depthTargetDesc.HasDepth = true;
				DepthTargets = device->CreateRenderTargetSet(depthTargetDesc);
				if (DepthTargets == nullptr)
				{
					Error = "depth render target set creation failed";
					return false;
				}

				RHITextureDesc colorDesc;
				colorDesc.Name = "RHIShadowTileProbeColor";
				colorDesc.Width = kAtlasWidth;
				colorDesc.Height = kAtlasHeight;
				colorDesc.Format = TextureFormat::RGBA8;
				colorDesc.RenderTarget = true;
				colorDesc.Sampler.Filter = FilterMode::NEAREST;
				colorDesc.Sampler.Wrap = WrapMode::CLAMP_TO_EDGE;
				ColorTexture = device->CreateTexture(colorDesc);
				if (ColorTexture == nullptr)
				{
					Error = "color texture creation failed";
					return false;
				}

				RHIRenderTargetSetDesc colorTargetDesc;
				colorTargetDesc.Colors.resize(1);
				colorTargetDesc.Colors[0].Texture = ColorTexture;
				ColorTargets = device->CreateRenderTargetSet(colorTargetDesc);
				if (ColorTargets == nullptr)
				{
					Error = "color render target set creation failed";
					return false;
				}

				auto sourceBlob = [](const std::string &text) {
					RHIShaderBlob blob;
					blob.Data.assign(text.begin(), text.end());
					blob.IsSource = true;
					return blob;
				};
				auto compile = [&](const char *name, const char *source, RHIShaderModuleRef &out) {
#if FURY_RHI_WEBGPU
					// WebGPU shaders come from the pre-generated WGSL pair;
					// the runtime has no WGSL compiler.
					if (device->GetBackend() == RHIBackend::WEBGPU)
					{
						webgpu::WgpuContext &context = static_cast<RHIWebGPUDevice *>(device)->GetContext();
						auto makeModule = [](webgpu::WgpuContext &ctx, const std::string &wgsl, const std::string &label) {
							WGPUShaderSourceWGSL wgslSource = WGPU_SHADER_SOURCE_WGSL_INIT;
							wgslSource.code = { wgsl.c_str(), WGPU_STRLEN };
							WGPUShaderModuleDescriptor desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
							desc.label = { label.c_str(), WGPU_STRLEN };
							desc.nextInChain = &wgslSource.chain;
							return wgpuDeviceCreateShaderModule(ctx.Device, &desc);
						};
						const ShaderModuleCompile compiled = std::strcmp(name, "RHIShadowTileDepth") == 0
							? BuildShadowTileDepthWgslCompile() : BuildShadowTileVisualizeWgslCompile();
						WGPUShaderModule vertexModule = makeModule(context, compiled.vertex.wgsl, std::string(name) + ".vert");
						WGPUShaderModule fragmentModule = makeModule(context, compiled.fragment.wgsl, std::string(name) + ".frag");
						if (vertexModule != nullptr && fragmentModule != nullptr)
							out = std::make_shared<WebGPUShaderModule>(context, compiled, vertexModule, fragmentModule);
						else
						{
							if (vertexModule != nullptr)
								wgpuShaderModuleRelease(vertexModule);
							if (fragmentModule != nullptr)
								wgpuShaderModuleRelease(fragmentModule);
						}
					}
					else
#endif
					{
						const ShaderCompileInput input = BuildShaderCompileInput(name, source, {}, false, false);
						out = device->CreateShaderModule(name, sourceBlob(input.vertexSource),
							sourceBlob(input.fragmentSource), RHIShaderBlob{});
					}
					if (out == nullptr || !out->IsValid())
					{
						Error = std::string("shader compile failed: ") + name;
						return false;
					}
					return true;
				};
				RHIShaderModuleRef depthModule, visualizeModule;
				if (!compile("RHIShadowTileDepth", kDepthShader, depthModule)
					|| !compile("RHIShadowTileVisualize", kVisualizeShader, visualizeModule))
					return false;

				RHIGraphicsPipelineDesc patternDesc;
				patternDesc.Name = "RHIShadowTilePattern";
				patternDesc.DepthTest = true;
				patternDesc.DepthWrite = true;
				patternDesc.DepthFunc = CompareMode::LESS;
				patternDesc.ColorWrite = false;
				patternDesc.Cull = CullMode::NONE;
				RHIVertexAttribute positionAttribute;
				positionAttribute.Name = "vertex_position";
				positionAttribute.Format = RHIVertexFormat::FLOAT3;
				positionAttribute.Location = 0;
				positionAttribute.Stride = 12;
				patternDesc.VertexAttributes.push_back(positionAttribute);
				PatternPipeline = device->CreateGraphicsPipeline(patternDesc, depthModule);
				if (PatternPipeline == nullptr)
				{
					Error = "pattern pipeline creation failed";
					return false;
				}

				RHIGraphicsPipelineDesc clearDesc = patternDesc;
				clearDesc.Name = "RHIShadowTileClear";
				clearDesc.DepthFunc = CompareMode::ALWAYS;
				ClearPipeline = device->CreateGraphicsPipeline(clearDesc, depthModule);
				if (ClearPipeline == nullptr)
				{
					Error = "clear pipeline creation failed";
					return false;
				}

				RHIGraphicsPipelineDesc visualizeDesc;
				visualizeDesc.Name = "RHIShadowTileVisualize";
				visualizeDesc.DepthTest = false;
				visualizeDesc.DepthWrite = false;
				visualizeDesc.Cull = CullMode::NONE;
				visualizeDesc.VertexAttributes.push_back(positionAttribute);
				VisualizePipeline = device->CreateGraphicsPipeline(visualizeDesc, visualizeModule);
				if (VisualizePipeline == nullptr)
				{
					Error = "visualize pipeline creation failed";
					return false;
				}

				static const float vertices[] = {
					-1.0f, -1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f,
					-1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f, -1.0f, 1.0f, 0.0f
				};
				RHIBufferDesc bufferDesc;
				bufferDesc.Name = "RHIShadowTileProbeVertices";
				bufferDesc.Type = RHIBufferType::VERTEX;
				bufferDesc.Size = sizeof(vertices);
				QuadBuffer = device->CreateBuffer(bufferDesc, vertices);
				if (QuadBuffer == nullptr)
				{
					Error = "vertex buffer creation failed";
					return false;
				}

				Geometry.MeshName = "RHIShadowTileProbe";
				Geometry.ChannelCount = 1;
				Geometry.Channels[0].Name = "vertex_position";
				Geometry.Channels[0].Attrib = 0;
				Geometry.Channels[0].Buffer = QuadBuffer;
				Geometry.Channels[0].Empty = false;
				Geometry.Channels[0].Components = 3;

				Values.assign(static_cast<size_t>(kAtlasWidth) * kAtlasHeight, 0.0f);
				return true;
			}

			void TileProbe::DrawQuad(RHICommandList *cmd, const TileRect &viewport, const TileRect &scissor,
				const float clip[4], float depth, float mode)
			{
				cmd->SetViewport(viewport.X, viewport.Y, viewport.W, viewport.H);
				cmd->SetScissor(true, scissor.X, scissor.Y, scissor.W, scissor.H);
				cmd->SetUniformFloat("u_clip", clip[0], clip[1], clip[2], clip[3]);
				cmd->SetUniformFloat("u_depth", depth, kRampBase, kRampScale, 0.0f);
				cmd->SetUniformFloat("u_mode", mode);
				cmd->Draw(6);
			}

			void TileProbe::DrawTileClear(RHICommandList *cmd, const TileRect &viewport, const TileRect &scissor)
			{
				static const float full[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
				cmd->SetPipeline(ClearPipeline);
				DrawQuad(cmd, viewport, scissor, full, 1.0f, 0.0f);
				cmd->SetPipeline(PatternPipeline);
			}

			bool TileProbe::Run(const std::function<void(RHICommandList *)> &depthPhase)
			{
				RHIDevice *device = GRHIDevice;
				RHICommandList *cmd = device->GetCommandList();

				device->BeginFrame();
				cmd->BeginRenderTargets(DepthTargets, ClearMode::NONE, Color::White);
				cmd->SetPipeline(PatternPipeline);
				cmd->SetVertexBuffer(QuadBuffer);
				cmd->SetMeshGeometry(Geometry);
				// GL's glClear honours the depth write mask, so the full
				// clear runs with a depth-writing pipeline bound.
				cmd->SetScissor(false, 0, 0, kAtlasWidth, kAtlasHeight);
				cmd->Clear(ClearMode::DEPTH, Color::White);
				depthPhase(cmd);
				cmd->SetScissor(false, 0, 0, kAtlasWidth, kAtlasHeight);
				cmd->EndRenderTargets();

				cmd->BeginRenderTargets(ColorTargets, ClearMode::COLOR, Color(0, 0, 0, 1));
				cmd->SetPipeline(VisualizePipeline);
				cmd->SetVertexBuffer(QuadBuffer);
				cmd->SetMeshGeometry(Geometry);
				cmd->SetViewport(0, 0, kAtlasWidth, kAtlasHeight);
				cmd->SetTexture("u_depth_texture", DepthTexture);
				cmd->Draw(6);
				cmd->EndRenderTargets();
				device->EndFrame();
				device->Present();

				RHIPixelData pixels;
				if (!device->Readback(ColorTexture, pixels) || pixels.Width != kAtlasWidth
					|| pixels.Height != kAtlasHeight || pixels.Pixels.size() < Values.size() * 4)
				{
					Error = "readback failed";
					return false;
				}
				for (size_t i = 0; i < Values.size(); ++i)
					Values[i] = (static_cast<float>(pixels.Pixels[i * 4]) * 256.0f
						+ static_cast<float>(pixels.Pixels[i * 4 + 1])) / 65535.0f;
				return true;
			}

			bool TileProbe::Expect(int x, int y, float expected, const char *label)
			{
				const float actual = Values[static_cast<size_t>(y) * kAtlasWidth + x];
				if (std::fabs(actual - expected) <= kTolerance)
					return true;
				if (Failures < 8)
					FURYE << "RHI shadow tile probe: " << label << " texel (" << x << "," << y
						<< ") expected " << expected << ", got " << actual;
				++Failures;
				return false;
			}

			bool TileProbe::ExpectRect(const TileRect &rect, float expected, const char *label)
			{
				bool ok = true;
				for (int y = rect.Y; y < rect.Y + rect.H; ++y)
					for (int x = rect.X; x < rect.X + rect.W; ++x)
						ok = Expect(x, y, expected, label) && ok;
				return ok;
			}

			bool TileProbe::ExpectOutside(const std::vector<TileRect> &rects, float expected, const char *label)
			{
				bool ok = true;
				for (int y = 0; y < kAtlasHeight; ++y)
				{
					for (int x = 0; x < kAtlasWidth; ++x)
					{
						bool covered = false;
						for (const TileRect &rect : rects)
							covered = covered || rect.Contains(x, y);
						if (!covered)
							ok = Expect(x, y, expected, label) && ok;
					}
				}
				return ok;
			}

			float TileProbe::FetchTile(const TileRect &tile, float u, float v) const
			{
				const float fx = tile.X + u * tile.W - 0.5f;
				const float fy = tile.Y + v * tile.H - 0.5f;
				const int x0 = static_cast<int>(std::floor(fx));
				const int y0 = static_cast<int>(std::floor(fy));
				const float tx = fx - x0;
				const float ty = fy - y0;
				const int minX = tile.X - kGutter;
				const int maxX = tile.X + tile.W + kGutter - 1;
				const int minY = tile.Y - kGutter;
				const int maxY = tile.Y + tile.H + kGutter - 1;
				auto at = [&](int x, int y) {
					return Values[static_cast<size_t>(std::clamp(y, minY, maxY)) * kAtlasWidth
						+ std::clamp(x, minX, maxX)];
				};
				const float top = at(x0, y0) * (1.0f - tx) + at(x0 + 1, y0) * tx;
				const float bottom = at(x0, y0 + 1) * (1.0f - tx) + at(x0 + 1, y0 + 1) * tx;
				return top * (1.0f - ty) + bottom * ty;
			}

			bool TileProbe::Passed(const char *name) const
			{
				if (Failures != 0)
				{
					FURYE << "RHI shadow tile probe (" << name << "): FAIL, " << Failures << " mismatches";
					return false;
				}
				FURYI << "RHI shadow tile probe (" << name << "): PASS on "
					<< BackendToString(GRHIDevice->GetBackend());
				return true;
			}

			int RunViewportProbe()
			{
				TileProbe probe;
				if (!probe.Initialize())
				{
					FURYE << "RHI shadow tile probe (viewport): " << probe.Error;
					return 1;
				}

				const TileRect columnTile = { 7, 5, 13, 9 };
				const TileRect rowTile = { kAtlasWidth - 29, kAtlasHeight - 17, 29, 17 };
				const TileRect scissorTile = { 30, 20, 21, 11 };
				const TileRect whole = { 0, 0, kAtlasWidth, kAtlasHeight };
				static const float full[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
				if (!probe.Run([&](RHICommandList *cmd) {
					probe.DrawQuad(cmd, columnTile, columnTile, full, 0.0f, 1.0f);
					probe.DrawQuad(cmd, rowTile, rowTile, full, 0.0f, 2.0f);
					probe.DrawQuad(cmd, whole, scissorTile, full, 0.0f, 1.0f);
				}))
				{
					FURYE << "RHI shadow tile probe (viewport): " << probe.Error;
					return 1;
				}

				for (int y = columnTile.Y; y < columnTile.Y + columnTile.H; ++y)
					for (int x = columnTile.X; x < columnTile.X + columnTile.W; ++x)
						probe.Expect(x, y, kRampBase + kRampScale * ((x - columnTile.X + 0.5f) / columnTile.W),
							"column ramp");
				for (int y = rowTile.Y; y < rowTile.Y + rowTile.H; ++y)
					for (int x = rowTile.X; x < rowTile.X + rowTile.W; ++x)
						probe.Expect(x, y, kRampBase + kRampScale * ((y - rowTile.Y + 0.5f) / rowTile.H),
							"row ramp");
				// Scissor-only tile: the viewport spans the whole target.
				for (int y = scissorTile.Y; y < scissorTile.Y + scissorTile.H; ++y)
					for (int x = scissorTile.X; x < scissorTile.X + scissorTile.W; ++x)
						probe.Expect(x, y, kRampBase + kRampScale * ((x + 0.5f) / kAtlasWidth),
							"scissor ramp");
				probe.ExpectOutside({ columnTile, rowTile, scissorTile }, 1.0f, "outside tiles");
				return probe.Passed("viewport") ? 0 : 1;
			}

			int RunClearProbe()
			{
				TileProbe probe;
				if (!probe.Initialize())
				{
					FURYE << "RHI shadow tile probe (clear): " << probe.Error;
					return 1;
				}

				const TileRect tileA = { 7, 5, 13, 9 };
				const TileRect tileB = { 40, 22, 29, 17 };
				const TileRect tileC = { 24, 46, 11, 7 };
				const TileRect whole = { 0, 0, kAtlasWidth, kAtlasHeight };
				static const float full[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
				if (!probe.Run([&](RHICommandList *cmd) {
					probe.DrawQuad(cmd, tileA, tileA, full, 0.5f, 0.0f);
					probe.DrawQuad(cmd, tileB, tileB, full, 0.25f, 0.0f);
					probe.DrawQuad(cmd, tileC, tileC, full, 0.75f, 0.0f);
					probe.DrawTileClear(cmd, tileA, tileA);
					probe.DrawTileClear(cmd, whole, tileC);
				}))
				{
					FURYE << "RHI shadow tile probe (clear): " << probe.Error;
					return 1;
				}

				probe.ExpectRect(tileA, 1.0f, "cleared tile");
				probe.ExpectRect(tileC, 1.0f, "scissor-cleared tile");
				probe.ExpectRect(tileB, 0.25f, "neighbouring tile");
				probe.ExpectOutside({ tileA, tileB, tileC }, 1.0f, "outside tiles");
				return probe.Passed("clear") ? 0 : 1;
			}

			int RunGutterProbe()
			{
				TileProbe probe;
				if (!probe.Initialize())
				{
					FURYE << "RHI shadow tile probe (gutter): " << probe.Error;
					return 1;
				}

				const int tileSize = 16;
				const int expandedSize = tileSize + 2 * kGutter;
				const TileRect tile = { 8, 6, tileSize, tileSize };
				const TileRect expanded = { tile.X - kGutter, tile.Y - kGutter, expandedSize, expandedSize };
				const TileRect crossingTile = { 52, 30, tileSize, tileSize };
				const TileRect crossingExpanded = { crossingTile.X - kGutter, crossingTile.Y - kGutter,
					expandedSize, expandedSize };
				// Widened projection: the nominal frustum lands on the sampled tile.
				const float nominal = static_cast<float>(tileSize) / static_cast<float>(expandedSize);
				const float full[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
				const float widened[4] = { 0.0f, 0.0f, nominal, nominal };
				// Caster crossing the right edge of the nominal frustum.
				const float crossingStart = nominal - 0.5f;
				const float crossing[4] = { (1.0f + crossingStart) * 0.5f, 0.0f, (1.0f - crossingStart) * 0.5f, 1.0f };
				if (!probe.Run([&](RHICommandList *cmd) {
					probe.DrawQuad(cmd, expanded, expanded, full, 0.8f, 0.0f);
					probe.DrawQuad(cmd, expanded, expanded, widened, 0.3f, 0.0f);
					probe.DrawQuad(cmd, crossingExpanded, crossingExpanded, crossing, 0.3f, 0.0f);
				}))
				{
					FURYE << "RHI shadow tile probe (gutter): " << probe.Error;
					return 1;
				}

				for (int y = expanded.Y; y < expanded.Y + expanded.H; ++y)
					for (int x = expanded.X; x < expanded.X + expanded.W; ++x)
						probe.Expect(x, y, tile.Contains(x, y) ? 0.3f : 0.8f, "nominal tile and gutter");

				// The crossing caster's left edge falls on a texel edge, so
				// that column is left to the rasterizer's fill rule.
				const int boundaryColumn = crossingExpanded.X
					+ static_cast<int>(std::lround((crossingStart + 1.0f) * 0.5f * expandedSize));
				for (int y = crossingExpanded.Y; y < crossingExpanded.Y + crossingExpanded.H; ++y)
				{
					for (int x = crossingExpanded.X; x < crossingExpanded.X + crossingExpanded.W; ++x)
					{
						if (x > boundaryColumn)
							probe.Expect(x, y, 0.3f, "crossing caster");
						else if (x < boundaryColumn)
							probe.Expect(x, y, 1.0f, "before crossing caster");
					}
				}

				probe.ExpectOutside({ expanded, crossingExpanded }, 1.0f, "outside tiles");

				const float edge = probe.FetchTile(crossingTile, 1.0f, 0.5f);
				if (std::fabs(edge - 0.3f) > kTolerance)
				{
					FURYE << "RHI shadow tile probe: edge fetch on the crossing caster expected 0.3, got " << edge;
					++probe.Failures;
				}
				const float ring = probe.FetchTile(tile, 1.0f, 0.5f);
				if (std::fabs(ring - 0.55f) > kTolerance)
				{
					FURYE << "RHI shadow tile probe: edge fetch across the nominal boundary expected 0.55, got " << ring;
					++probe.Failures;
				}
				return probe.Passed("gutter") ? 0 : 1;
			}
		}

		int ProbeShadowTileViewport()
		{
			if (GRHIDevice == nullptr)
				return 1;
			return RunViewportProbe();
		}

		int ProbeShadowTileClear()
		{
			if (GRHIDevice == nullptr)
				return 1;
			return RunClearProbe();
		}

		int ProbeShadowTileGutter()
		{
			if (GRHIDevice == nullptr)
				return 1;
			return RunGutterProbe();
		}
	}
}
