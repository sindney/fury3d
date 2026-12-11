#include "Fury/RHI/RHIBackend.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <string>

#include "Fury/FileUtil.h"
#include "Fury/Log.h"
#include "Fury/ProbeVolumeRHI.h"
#include "Fury/RHI/RHICommandList.h"
#include "Fury/ShaderCache.h"

namespace fury
{
	namespace RHI
	{
		namespace
		{
			constexpr float kCameraFar = 10000.0f;
			constexpr float kViewDistance = 200.0f;
			constexpr float kSH0 = 3.54490770f;

			struct SampleResult
			{
				std::array<float, 4> Values{};
				bool Ok = false;
			};

			ProbePlacementResult MakeSingleBrick()
			{
				ProbePlacementResult placement;
				placement.BoundsMin = Vector4(0.0f, 0.0f, 0.0f);
				placement.BoundsMax = Vector4(300.0f, 300.0f, 300.0f);
				placement.GlobalOrigin = ProbeKey{};
				placement.MinSpacing = 100.0f;
				placement.LevelCount = 1;
				placement.Bricks.push_back({ ProbeKey{}, 0, 0 });
				for (int z = 0; z < 4; ++z)
					for (int y = 0; y < 4; ++y)
						for (int x = 0; x < 4; ++x)
							placement.UniqueProbes.push_back({ x, y, z });
				placement.IndirectionDimensions = { 1, 1, 1 };
				placement.Indirection.push_back({ 0, 0 });
				placement.AtlasTiles = { 1, 1, 1 };
				return placement;
			}

			ProbePlacementResult MakeLevelBricks()
			{
				ProbePlacementResult placement;
				placement.BoundsMin = Vector4(0.0f, 0.0f, 0.0f);
				placement.BoundsMax = Vector4(900.0f, 900.0f, 900.0f);
				placement.GlobalOrigin = ProbeKey{};
				placement.MinSpacing = 100.0f;
				placement.LevelCount = 2;
				placement.Bricks.push_back({ ProbeKey{ 6, 0, 0 }, 0, 0 });
				placement.Bricks.push_back({ ProbeKey{}, 1, 1 });
				for (const ProbeBrick &brick : placement.Bricks)
				{
					const int stride = brick.Level == 0 ? 1 : 3;
					for (int z = 0; z < 4; ++z)
						for (int y = 0; y < 4; ++y)
							for (int x = 0; x < 4; ++x)
							{
								const ProbeKey key{ brick.Origin.X + x * stride,
									brick.Origin.Y + y * stride, brick.Origin.Z + z * stride };
								if (std::find(placement.UniqueProbes.begin(), placement.UniqueProbes.end(), key) == placement.UniqueProbes.end())
									placement.UniqueProbes.push_back(key);
							}
				}
				placement.IndirectionDimensions = { 3, 3, 3 };
				for (int z = 0; z < 3; ++z)
					for (int y = 0; y < 3; ++y)
						for (int x = 0; x < 3; ++x)
							placement.Indirection.push_back(x == 2 && y == 0 && z == 0
								? ProbeIndirectionCell{ 0, 0 } : ProbeIndirectionCell{ 1, 1 });
				placement.AtlasTiles = { 2, 1, 1 };
				return placement;
			}

			ProbeVolumeData MakeData(const ProbePlacementResult &placement,
				const std::function<float(const ProbeKey &)> &value,
				const std::function<bool(const ProbeKey &)> &valid = {})
			{
				ProbeVolumeData data;
				data.Placement = placement;
				data.Settings.SkyOcclusion = false;
				data.StaticSH.resize(placement.UniqueProbes.size());
				data.OriginalValidity.resize(placement.UniqueProbes.size());
				for (std::size_t i = 0; i < placement.UniqueProbes.size(); ++i)
				{
					const ProbeKey &key = placement.UniqueProbes[i];
					const float v = value(key) * kSH0;
					data.StaticSH[i].Coefficients[0] = Vector4(v, v, v);
					data.OriginalValidity[i] = !valid || valid(key) ? 1.0f : 0.0f;
				}
				return data;
			}

			RHITextureRef MakeTexture(const char *name, TextureFormat format, bool renderTarget = false)
			{
				RHITextureDesc desc;
				desc.Name = name;
				desc.Width = 1;
				desc.Height = 1;
				desc.Format = format;
				desc.RenderTarget = renderTarget;
				desc.Sampler.Filter = FilterMode::NEAREST;
				return GRHIDevice->CreateTexture(desc);
			}

			RHIShaderBlob SourceBlob(const std::string &source)
			{
				RHIShaderBlob blob;
				blob.Data.assign(source.begin(), source.end());
				blob.IsSource = true;
				return blob;
			}

			bool ReplaceInclude(std::string &source, const std::string &directive, const std::string &include)
			{
				const std::size_t position = source.find(directive);
				if (position == std::string::npos)
					return false;
				source.replace(position, directive.size(), include);
				return true;
			}

			class SamplingFixture
			{
			public:
				bool Initialize()
				{
					std::string source, sh9, gbuffer;
					if (!FileUtil::LoadString("Resource/Shader/Lambert/ProbeVolume.glsl", source)
						|| !FileUtil::LoadString("Resource/Shader/SH9.glsl", sh9)
						|| !FileUtil::LoadString("Resource/Shader/GBufferCommon.glsl", gbuffer)
						|| !ReplaceInclude(source, "#include \"../SH9.glsl\"", sh9)
						|| !ReplaceInclude(source, "#include \"../GBufferCommon.glsl\"", gbuffer))
						return Fail("shader fixture load failed");
					const ShaderCompileInput input = BuildShaderCompileInput("RHIProbeVolumeGolden", source, {}, false, false);
					m_Module = GRHIDevice->CreateShaderModule("RHIProbeVolumeGolden",
						SourceBlob(input.vertexSource), SourceBlob(input.fragmentSource), RHIShaderBlob{});
					if (m_Module == nullptr || !m_Module->IsValid())
						return Fail("shader compilation failed");

					RHIGraphicsPipelineDesc desc;
					desc.Name = "RHIProbeVolumeGolden";
					desc.DepthTest = false;
					desc.DepthWrite = false;
					RHIVertexAttribute position;
					position.Name = "vertex_position";
					position.Format = RHIVertexFormat::FLOAT3;
					position.Location = 0;
					position.Stride = 12;
					desc.VertexAttributes.push_back(position);
					RHIVertexAttribute uv;
					uv.Name = "vertex_uv";
					uv.Format = RHIVertexFormat::FLOAT2;
					uv.Location = 1;
					uv.Stride = 8;
					desc.VertexAttributes.push_back(uv);
					m_Pipeline = GRHIDevice->CreateGraphicsPipeline(desc, m_Module);
					if (m_Pipeline == nullptr)
						return Fail("pipeline creation failed");

					static const float positions[] = { -1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f };
					static const float uvs[] = { 0.0f, 0.0f, 2.0f, 0.0f, 0.0f, 2.0f };
					RHIBufferDesc bufferDesc;
					bufferDesc.Type = RHIBufferType::VERTEX;
					bufferDesc.Name = "RHIProbeVolumeGoldenPositions";
					bufferDesc.Size = sizeof(positions);
					m_Positions = GRHIDevice->CreateBuffer(bufferDesc, positions);
					bufferDesc.Name = "RHIProbeVolumeGoldenUVs";
					bufferDesc.Size = sizeof(uvs);
					m_UVs = GRHIDevice->CreateBuffer(bufferDesc, uvs);
					m_Normal = MakeTexture("RHIProbeVolumeGoldenNormal", TextureFormat::RGBA8);
					m_Depth = MakeTexture("RHIProbeVolumeGoldenDepth", TextureFormat::R32F);
					m_Ambient = MakeTexture("RHIProbeVolumeGoldenAmbient", TextureFormat::RGBA16F);
					m_Target = MakeTexture("RHIProbeVolumeGoldenTarget", TextureFormat::RGBA8, true);
					if (m_Positions == nullptr || m_UVs == nullptr || m_Normal == nullptr || m_Depth == nullptr
						|| m_Ambient == nullptr || m_Target == nullptr)
						return Fail("resource creation failed");
					const float zero[4] = {};
					GRHIDevice->UpdateTextureFloat32(m_Ambient, zero, 4, 0, -1);
					RHIRenderTargetSetDesc targetDesc;
					targetDesc.Colors.resize(1);
					targetDesc.Colors[0].Texture = m_Target;
					m_Targets = GRHIDevice->CreateRenderTargetSet(targetDesc);
					if (m_Targets == nullptr)
						return Fail("render target set creation failed");

					m_Geometry.MeshName = "RHIProbeVolumeGolden";
					m_Geometry.ChannelCount = 2;
					m_Geometry.Channels[0].Name = "vertex_position";
					m_Geometry.Channels[0].Attrib = 0;
					m_Geometry.Channels[0].Buffer = m_Positions;
					m_Geometry.Channels[0].Dirty = false;
					m_Geometry.Channels[0].Empty = false;
					m_Geometry.Channels[0].Components = 3;
					m_Geometry.Channels[1].Name = "vertex_uv";
					m_Geometry.Channels[1].Attrib = 1;
					m_Geometry.Channels[1].Buffer = m_UVs;
					m_Geometry.Channels[1].Dirty = false;
					m_Geometry.Channels[1].Empty = false;
					m_Geometry.Channels[1].Components = 2;
					return true;
				}

				SampleResult Sample(const ProbeVolumeRHIGeneration::Ptr &generation, const Vector4 &position,
					bool positiveY, float normalBias, int debugMode = 0)
				{
					SampleResult result;
					const unsigned char normal[4] = { 128, static_cast<unsigned char>(positiveY ? 255 : 0), 0, 255 };
					const float depth = kViewDistance / kCameraFar;
					GRHIDevice->UpdateTexture(m_Normal, normal, 4);
					GRHIDevice->UpdateTextureFloat32(m_Depth, &depth, 1, 0, -1);
					const auto &layout = generation->GetLayout();
					Matrix4 cameraWorld;
					cameraWorld.Translate(position + Vector4(0.0f, 0.0f, kViewDistance));
					Matrix4 identity;

					GRHIDevice->BeginFrame();
					RHICommandList *cmd = GRHIDevice->GetCommandList();
					cmd->BeginRenderTargets(m_Targets, ClearMode::COLOR, Color(0.0f, 0.0f, 0.0f, 0.0f));
					cmd->SetPipeline(m_Pipeline);
					cmd->SetVertexBuffer(m_Positions, 0);
					cmd->SetVertexBuffer(m_UVs, 1);
					cmd->SetMeshGeometry(m_Geometry);
					cmd->SetUniformMatrix("projection_matrix", identity);
					cmd->SetUniformMatrix("invert_view_matrix", identity);
					cmd->SetUniformMatrix("u_camera_world", cameraWorld);
					cmd->SetUniformFloat("camera_far", kCameraFar);
					cmd->SetUniformFloat("u_bounds_min", layout.BoundsMin.x, layout.BoundsMin.y, layout.BoundsMin.z);
					cmd->SetUniformFloat("u_bounds_max", layout.BoundsMax.x, layout.BoundsMax.y, layout.BoundsMax.z);
					cmd->SetUniformFloat("u_global_origin", static_cast<float>(layout.GlobalOrigin.X),
						static_cast<float>(layout.GlobalOrigin.Y), static_cast<float>(layout.GlobalOrigin.Z));
					cmd->SetUniformFloat("u_indirection_dimensions", static_cast<float>(layout.IndirectionDimensions[0]),
						static_cast<float>(layout.IndirectionDimensions[1]), static_cast<float>(layout.IndirectionDimensions[2]));
					cmd->SetUniformFloat("u_atlas_tiles", static_cast<float>(layout.AtlasTiles[0]),
						static_cast<float>(layout.AtlasTiles[1]), static_cast<float>(layout.AtlasTiles[2]));
					cmd->SetUniformFloat("u_min_spacing", layout.MinSpacing);
					cmd->SetUniformFloat("u_level_count", static_cast<float>(layout.LevelCount));
					cmd->SetUniformFloat("u_normal_bias", normalBias);
					cmd->SetUniformFloat("u_ambient", 0.0f);
					cmd->SetUniformInt("u_sky_occlusion", 0);
					cmd->SetUniformInt("u_ambient_sh_enabled", 0);
					cmd->SetUniformInt("u_debug_mode", debugMode);
					static const char *staticNames[] = { "u_probe_sh0", "u_probe_sh1", "u_probe_sh2", "u_probe_sh3",
						"u_probe_sh4", "u_probe_sh5", "u_probe_sh6" };
					static const char *skyNames[] = { "u_probe_sky0", "u_probe_sky1", "u_probe_sky2" };
					cmd->SetTextureUnitCursor(0);
					cmd->SetTexture("gbuffer_normal", m_Normal);
					cmd->SetTexture("gbuffer_depth", m_Depth);
					const auto &staticAtlases = generation->GetStaticAtlases();
					for (int i = 0; i < 7; ++i)
						cmd->SetTexture(staticNames[i], staticAtlases[i]);
					const auto &skyAtlases = generation->GetSkyAtlases();
					for (int i = 0; i < 3; ++i)
						cmd->SetTexture(skyNames[i], skyAtlases[i]);
					cmd->SetTexture("u_probe_indirection", generation->GetIndirectionTexture());
					cmd->SetTexture("u_ambient_sh", m_Ambient);
					cmd->Draw(3);
					cmd->EndRenderTargets();
					GRHIDevice->EndFrame();
					GRHIDevice->Present();

					RHIPixelData readback;
					result.Ok = GRHIDevice->Readback(m_Target, readback) && readback.Pixels.size() == 4;
					if (result.Ok)
						for (int i = 0; i < 4; ++i)
							result.Values[i] = readback.Pixels[i] / 255.0f;
					return result;
				}

				bool Fail(const std::string &message)
				{
					FURYE << "RHI probe volume golden: " << message;
					return false;
				}

			private:
				RHIShaderModuleRef m_Module;
				RHIGraphicsPipelineRef m_Pipeline;
				RHIBufferRef m_Positions;
				RHIBufferRef m_UVs;
				RHITextureRef m_Normal;
				RHITextureRef m_Depth;
				RHITextureRef m_Ambient;
				RHITextureRef m_Target;
				RHIRenderTargetSetRef m_Targets;
				RHIMeshGeometryDesc m_Geometry;
			};

			bool Check(SamplingFixture &fixture, const ProbeVolumeRHIGeneration::Ptr &generation,
				const char *name, const Vector4 &position, float expected, bool positiveY = true,
				float normalBias = 0.0f, int debugMode = 0, bool discarded = false)
			{
				const SampleResult sample = fixture.Sample(generation, position, positiveY, normalBias, debugMode);
				if (!sample.Ok)
					return fixture.Fail(std::string(name) + ": readback failed");
				const float expectedAlpha = discarded ? 0.0f : 1.0f;
				const float expectedValue = discarded ? 0.0f : expected;
				constexpr float tolerance = 2.5f / 255.0f;
				for (int channel = 0; channel < 4; ++channel)
				{
					const float wanted = channel == 3 ? expectedAlpha : expectedValue;
					if (std::fabs(sample.Values[channel] - wanted) > tolerance)
					{
						FURYE << "RHI probe volume golden: " << name << " channel " << channel
							<< " expected " << wanted << ", got " << sample.Values[channel];
						return false;
					}
				}
				return true;
			}

			ProbeVolumeRHIGeneration::Ptr Upload(SamplingFixture &fixture, const ProbeVolumeData &data)
			{
				std::string error;
				auto generation = ProbeVolumeRHIGeneration::Upload(data, error);
				if (generation == nullptr)
					fixture.Fail("upload failed: " + error);
				return generation;
			}
		}

		int ProbeVolumeSamplingGolden()
		{
			if (GRHIDevice == nullptr)
				return 1;
			SamplingFixture fixture;
			if (!fixture.Initialize())
				return 1;
			int checks = 0;
			auto expect = [&](bool value) { ++checks; return value; };

			const ProbePlacementResult single = MakeSingleBrick();
			ProbeVolumeData exact = MakeData(single, [](const ProbeKey &key) { return 0.2f + 0.2f * key.X; });
			auto exactGeneration = Upload(fixture, exact);
			if (exactGeneration == nullptr)
				return 1;
			for (int x = 0; x < 4; ++x)
				if (!expect(Check(fixture, exactGeneration, "exact probe", Vector4(x * 100.0f, 0.0f, 0.0f), 0.2f + 0.2f * x)))
					return 1;

			ProbeVolumeData linear = MakeData(single, [](const ProbeKey &key) {
				return 0.1f + 0.1f * key.X + 0.1f * key.Y + 0.1f * key.Z;
			});
			auto linearGeneration = Upload(fixture, linear);
			if (linearGeneration == nullptr || !expect(Check(fixture, linearGeneration, "partition of unity",
				Vector4(150.0f, 150.0f, 150.0f), 0.55f)))
				return 1;

			ProbeVolumeData invalid = MakeData(single, [](const ProbeKey &key) {
				return key.X == 1 && key.Y == 1 && key.Z == 1 ? 1.0f : 0.25f;
			}, [](const ProbeKey &key) { return key.X != 1 || key.Y != 1 || key.Z != 1; });
			auto invalidGeneration = Upload(fixture, invalid);
			if (invalidGeneration == nullptr
				|| !expect(Check(fixture, invalidGeneration, "invalid corner", Vector4(150.0f, 150.0f, 150.0f), 0.25f))
				|| !expect(Check(fixture, invalidGeneration, "valid weight", Vector4(150.0f, 150.0f, 150.0f),
					0.875f, true, 0.0f, 4)))
				return 1;

			ProbeVolumeData allInvalid = MakeData(single, [](const ProbeKey &) { return 0.8f; },
				[](const ProbeKey &) { return false; });
			auto invalidAllGeneration = Upload(fixture, allInvalid);
			if (invalidAllGeneration == nullptr || !expect(Check(fixture, invalidAllGeneration, "all invalid",
				Vector4(150.0f, 150.0f, 150.0f), 0.0f, true, 0.0f, 0, true)))
				return 1;

			ProbeVolumeData wall = MakeData(single, [](const ProbeKey &key) {
				return key.Y == 0 ? 0.2f : (key.Y == 1 ? 1.0f : 0.8f);
			}, [](const ProbeKey &key) { return key.Y != 1; });
			auto wallGeneration = Upload(fixture, wall);
			if (wallGeneration == nullptr
				|| !expect(Check(fixture, wallGeneration, "thin wall near side", Vector4(150.0f, 50.0f, 150.0f),
					0.2f, false, 50.0f))
				|| !expect(Check(fixture, wallGeneration, "thin wall retry", Vector4(150.0f, 50.0f, 150.0f),
					1.0f / 3.0f, false, 50.0f, 3))
				|| !expect(Check(fixture, wallGeneration, "thin wall far side", Vector4(150.0f, 150.0f, 150.0f),
					0.8f, true, 50.0f)))
				return 1;

			ProbeVolumeData levels = MakeData(MakeLevelBricks(), [](const ProbeKey &key) {
				return 0.05f + 0.1f * key.X + 0.01f * key.Y + 0.01f * key.Z;
			});
			auto levelGeneration = Upload(fixture, levels);
			if (levelGeneration == nullptr
				|| !expect(Check(fixture, levelGeneration, "coarse seam", Vector4(599.0f, 150.0f, 150.0f), 0.679f))
				|| !expect(Check(fixture, levelGeneration, "fine seam", Vector4(601.0f, 150.0f, 150.0f), 0.681f))
				|| !expect(Check(fixture, levelGeneration, "coarse level", Vector4(599.0f, 150.0f, 150.0f),
					1.0f, true, 0.0f, 1))
				|| !expect(Check(fixture, levelGeneration, "fine level", Vector4(601.0f, 150.0f, 150.0f),
					0.0f, true, 0.0f, 1))
				|| !expect(Check(fixture, levelGeneration, "outside bounds", Vector4(-1.0f, 150.0f, 150.0f),
					0.0f, true, 0.0f, 0, true)))
				return 1;

			FURYI << "RHI probe volume golden: PASS (" << checks << " checks)";
			return 0;
		}
	}
}
