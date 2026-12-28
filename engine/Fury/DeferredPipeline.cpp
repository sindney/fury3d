#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

// Debug-build picker trace machinery: rejection strings cost a
// snprintf per gate, so they exist only in FURY_BUILD_DEBUG builds.
#ifdef FURY_BUILD_DEBUG
#define FURY_SHADOW_REJECTF(...) do { \
	char rejBuf[256]; \
	std::snprintf(rejBuf, sizeof(rejBuf), __VA_ARGS__); \
	rejected.push_back(rejBuf); } while (0)
#else
#define FURY_SHADOW_REJECTF(...)
#endif

#include "Fury/BuoyancyComponent.h"
#include "Fury/AdaptiveProbeVolume.h"
#include "Fury/Archive.h"
#include "Fury/AssetStreamingRuntime.h"
#include "Fury/Camera.h"
#include "Fury/ClusterGrid.h"
#include "Fury/Console.h"
#include "Fury/ConsoleFeatures.h"
#include "Fury/Engine.h"
#include "Fury/Log.h"
#include "Fury/EnumUtil.h"
#include "Fury/EntityManager.h"
#include "Fury/FileUtil.h"
#include "Fury/RHI/RHIDevice.h"
#include "Fury/RHI/RHICommandList.h"
#include "Fury/FramePacket.h"
#include "Fury/Frustum.h"
#include "Fury/Gui.h"
#include "Fury/Joint.h"
#include "Fury/InputUtil.h"
#include "Fury/InstancedMeshRender.h"
#include "Fury/InstancedMeshStreamer.h"
#include "Fury/Light.h"
#include "Fury/MathUtil.h"
#include "Fury/Material.h"
#include "Fury/Mesh.h"
#include "Fury/MeshRender.h"
#include "Fury/MeshUtil.h"
#include "Fury/ParticleRenderer.h"
#include "Fury/ParticleSystem.h"
#include "Fury/Pass.h"
#include "Fury/Pipeline.h"
#include "Fury/PostProcessEffect.h"
#include "Fury/PostProcessRegistry.h"
#include "Fury/ProbeVolumeRHI.h"
#include "Fury/ProfilerGpu.h"
#include "Fury/ClusterRenderer.h"
#include "Fury/DeferredPipeline.h"
#include "Fury/RenderSettings.h"
#include "Fury/RenderThread.h"
#include "Fury/RenderTarget.h"
#include "Fury/SkyAtmosphere.h"
#include "Fury/OceanComponent.h"
#include "Fury/OcTree.h"
#include "Fury/PhysicsWorld.h"
#include "Fury/OceanWaves.h"
#include "Fury/RenderQuery.h"
#include "Fury/RenderMetrics.h"
#include "Fury/RenderUtil.h"
#include "Fury/Scene.h"
#include "Fury/SceneManager.h"
#include "Fury/SceneNode.h"
#include "Fury/Shader.h"
#include "Fury/SphereBounds.h"
#include "Fury/Texture.h"

#include <unordered_map>

namespace fury
{
namespace
{
	// FURY_DRAWCMD_CACHE=0 disables the draw-command cache (debug A/B).
	const bool kDrawCmdCache = std::getenv("FURY_DRAWCMD_CACHE") == nullptr
		|| std::getenv("FURY_DRAWCMD_CACHE")[0] != '0';

	const bool kClusterBench = std::getenv("FURY_CLUSTER_BENCH") != nullptr;

	// FURY_VEG_PREZ=0/1 overrides the vegetation_prez render setting (A/B).
	const char *kVegPreZEnv = std::getenv("FURY_VEG_PREZ");

	// Billboard shading-normal up bias: the fallback for materials that
	// carry no u_billboard_up_bias (assets baked before the uniform
	// existed). Matches the GLSL default in GBuffer.glsl -- GL keeps that
	// initializer, Metal's uniform block starts at zero, so a material
	// without the uniform would otherwise read 0 (camera-facing normal,
	// black billboards under a low sun).
	constexpr float kBillboardUpBias = 0.28f;

	void BindBillboardDefaults(const std::shared_ptr<Shader>& shader, const std::shared_ptr<Material>& material)
	{
		if (!material->GetUniform("u_billboard_up_bias"))
			shader->BindFloat("u_billboard_up_bias", kBillboardUpBias);
		if (!material->GetUniform("u_billboard_normal_atlas"))
			shader->BindFloat("u_billboard_normal_atlas", 0.0f);
		if (!material->GetUniform("u_billboard_pivot"))
			shader->BindFloat("u_billboard_pivot", 0.0f, 0.0f, 0.0f);
	}

	void RecordInstancedStreamingDemand(const PacketInstanced& pk, const PacketCamera& cam,
		uint64_t frame, float time)
	{
		auto mesh = pk.mesh;
		if (!mesh || !pk.caches)
			return;
		const unsigned int lodCount = mesh->GetLodCount();
		float aggregateCoverage = MeshRender::ComputeCoverageForBounds(pk.aggregateAABB,
			cam.invertWorldMatrix, cam.fov);
		unsigned int aggregateTier = MeshRender::PickLodForCoverage(*mesh, aggregateCoverage);
		unsigned int finest = lodCount - 1;
		float bestCoverage = 0.0f;
		bool visible = false;
		const bool hasCullDist = pk.cullDistance > 0.0f;
		const float cullDistSq = pk.cullDistance * pk.cullDistance;
		for (size_t i = 0; i < pk.caches->worlds.size(); ++i)
		{
			const Matrix4& world = pk.caches->worlds[i];
			const Vector4 worldPos(world.Raw[12], world.Raw[13], world.Raw[14]);
			if (hasCullDist)
			{
				Vector4 delta = worldPos - cam.worldPos;
				float jitter = MeshRender::ComputeLodJitter(worldPos);
				if (delta.SquareLength() > cullDistSq * jitter * jitter)
					continue;
			}
			const BoxBounds& bounds = pk.caches->aabbs[i];
			if (!cam.frustum.IsInsideFast(bounds))
				continue;
			float coverage = aggregateCoverage;
			unsigned int tier = aggregateTier;
			if (pk.hierarchical)
			{
				coverage = MeshRender::ComputeCoverageForBounds(bounds, cam.invertWorldMatrix, cam.fov);
				coverage *= MeshRender::ComputeLodJitter(worldPos);
				tier = MeshRender::PickLodForCoverage(*mesh, coverage);
			}
			visible = true;
			finest = std::min(finest, tier);
			bestCoverage = std::max(bestCoverage, std::max(0.0f, std::min(1.0f, coverage)));
		}
		if (!visible)
			return;
		AssetStreamingRuntime::RecordMeshDemand(mesh, finest, bestCoverage, true, frame, time);
		for (const auto& material : pk.materials)
		{
			if (!material)
				continue;
			for (const auto& [name, texture] : material->GetTextures())
			{
				if (!texture || !texture->IsStreamed())
					continue;
				AssetResidency residency = AssetStreamingRuntime::Manager()->Residency(texture->GetStreamRegistration().key);
				uint32_t base = residency.residentLevels.empty() ? 0 : (uint32_t)residency.residentLevels.size() - 1;
				uint32_t desired = bestCoverage >= 1.0f ? 0 : (uint32_t)std::lround((1.0f - bestCoverage) * base);
				AssetStreamingRuntime::RecordTextureDemand(texture, desired, bestCoverage, true, frame, time);
			}
		}
	}

	void CacheMaterialBindings(DrawCommand& cmd, bool billboard)
	{
		auto material = cmd.material;
		auto shader = cmd.shader;
		for (const auto& kv : material->GetTextures())
			cmd.textureBinds.push_back({shader->GetUniformLocation(kv.first), kv.second});
		if (!material->GetTexture(Material::NORMAL_TEXTURE))
			cmd.textureBinds.push_back({shader->GetUniformLocation(Material::NORMAL_TEXTURE), GetDummyNormalTexture()});
		for (const auto& kv : material->GetUniforms())
			cmd.uniformBinds.push_back({shader->GetUniformLocation(kv.first), kv.second});
		cmd.uniformBinds.push_back({shader->GetUniformLocation("normal_texture_valid"),
			Uniform1i::Create({material->GetTexture(Material::NORMAL_TEXTURE) ? 1 : 0})});
		if (billboard)
		{
			if (!material->GetUniform("u_billboard_up_bias"))
				cmd.uniformBinds.push_back({shader->GetUniformLocation("u_billboard_up_bias"), Uniform1f::Create({kBillboardUpBias})});
			if (!material->GetUniform("u_billboard_normal_atlas"))
				cmd.uniformBinds.push_back({shader->GetUniformLocation("u_billboard_normal_atlas"), Uniform1f::Create({0.0f})});
			if (!material->GetUniform("u_billboard_pivot"))
				cmd.uniformBinds.push_back({shader->GetUniformLocation("u_billboard_pivot"), Uniform3f::Create({0.0f, 0.0f, 0.0f})});
		}
	}

	RHICommandList *Cmd()
	{
		return GRHIDevice != nullptr ? GRHIDevice->GetCommandList() : nullptr;
	}

	// Fetches the depth variants for the veg pre-z pre-phase: the
	// prez_depth_* entries (DrawDepthLeagcy + LINEAR_DEPTH -- the shadow
	// variants write nonlinear z, which EQUAL-tests false against the
	// gbuffer's linear gl_FragDepth).
	PreZDepthShaders FetchPreZDepthShaders(Pipeline *pipeline)
	{
		const bool ssbo = InstancedMeshStreamer::Get().UseSSBO();
		const std::string suffix = ssbo ? "_ssbo_shader" : "_shader";
		PreZDepthShaders set;
		set.Plain = pipeline->GetShaderByName("prez_depth_shader");
		set.Skin = pipeline->GetShaderByName("prez_depth_skin_shader");
		set.AlphaTest = pipeline->GetShaderByName("prez_depth_alphatest_shader");
		set.AlphaTestWind = pipeline->GetShaderByName("prez_depth_alphatest_wind_shader");
		set.Wind = pipeline->GetShaderByName("prez_depth_wind_shader");
		set.Inst = pipeline->GetShaderByName("prez_depth_instanced" + suffix);
		set.InstAlphaTest = pipeline->GetShaderByName("prez_depth_alphatest_instanced" + suffix);
		set.InstAlphaTestWind = pipeline->GetShaderByName("prez_depth_alphatest_wind_instanced" + suffix);
		set.InstWind = pipeline->GetShaderByName("prez_depth_wind_instanced" + suffix);
		return set;
	}

	// True when at least one visible opaque unit/batch carries a PreZ
	// material (billboard tiers excluded -- they never pre-z).
	bool AnyPreZVisible(const FramePacket &packet)
	{
		for (const auto &unit : packet.opaqueUnits)
		{
			if (!unit.billboard && unit.material && unit.material->GetPreZ())
				return true;
		}
		for (const auto &pk : packet.instanced)
		{
			bool flagged = false;
			for (const auto &m : pk.materials)
			{
				if (m && m->GetPreZ())
				{
					flagged = true;
					break;
				}
			}
			if (!flagged)
				continue;
			for (const auto &b : pk.batches)
			{
				if (!b.Billboard && !b.WorldMatrices.empty())
					return true;
			}
		}
		return false;
	}

	bool PreZShadersCoverVisible(const FramePacket& packet, const PreZDepthShaders& shaders)
	{
		for (const auto& unit : packet.opaqueUnits)
		{
			auto material = unit.material;
			if (!unit.billboard && material && material->GetPreZ()
				&& !shaders.Pick(unit.mesh->IsSkinnedMesh(), material->GetAlphaMode() == AlphaMode::MASK
					&& material->GetTexture(Material::DIFFUSE_TEXTURE), material->GetWindEnabled()))
				return false;
		}
		for (const auto& pk : packet.instanced)
		{
			bool hasMeshBatch = false;
			for (const auto& batch : pk.batches)
				hasMeshBatch |= !batch.Billboard && !batch.WorldMatrices.empty();
			if (!hasMeshBatch) continue;
			for (const auto& material : pk.materials)
				if (material && material->GetPreZ()
					&& !shaders.PickInstanced(material->GetAlphaMode() == AlphaMode::MASK
						&& material->GetTexture(Material::DIFFUSE_TEXTURE), material->GetWindEnabled()))
					return false;
		}
		return true;
	}

	bool ClusterLodBackendActive(bool visibilityRequested)
	{
		if (GRHIDevice == nullptr)
			return false;
		const auto &caps = GRHIDevice->GetCapabilities();
		if (caps.SupportsCompute && caps.SupportsSSBO && caps.SupportsMultiDrawIndirect
			&& caps.SupportsIndirectFirstInstance && caps.SupportsIndirectCount && caps.MaxDrawIndirectCount > 0)
			return true;
		const auto backend = GRHIDevice->GetBackend();
		return visibilityRequested && caps.SupportsCompute && caps.SupportsSSBO && caps.MaxVisibilityPixels > 0
			&& (backend == RHIBackend::METAL || backend == RHIBackend::VULKAN);
	}

	const char *ClusterLodBackendUnavailableReason()
	{
		if (!GRHIDevice)
			return "no RHI device";
		const auto &caps = GRHIDevice->GetCapabilities();
		if (!caps.SupportsCompute || !caps.SupportsSSBO)
			return "compute or storage buffers are unsupported";
		if (!caps.SupportsMultiDrawIndirect || !caps.SupportsIndirectFirstInstance)
			return "multi-draw indirect or per-draw IDs are unsupported";
		if (!caps.SupportsIndirectCount)
			return "GPU-written indirect counts are unsupported";
		if (caps.MaxDrawIndirectCount == 0)
			return "indirect draw capacity is zero";
		return nullptr;
	}

	bool GatherClusterEligible(const std::shared_ptr<SceneNode> &node, bool enabled, bool perspective, bool visibilityRequested)
	{
		if (!enabled || !perspective || !ClusterLodBackendActive(visibilityRequested))
			return false;
		auto render = node->GetComponent<MeshRender>();
		auto mesh = render ? render->GetMesh() : nullptr;
		if (!mesh || mesh->IsSkinnedMesh() || mesh->GetSubMeshCount() == 0
			|| !mesh->GetClusterLodDescriptor() || !mesh->GetClusterLodDescriptor()->enabled
			|| !mesh->GetClusterLodAsset() || render->GetMaterialCount() < mesh->GetSubMeshCount())
			return false;
		if (render->GetActiveLod() != 0 && mesh->IsLodBillboard(render->GetActiveLod()))
			return false;
		for (unsigned int i = 0; i < render->GetMaterialCount(); ++i)
		{
			auto material = render->GetMaterial(i);
			if (!material || !material->GetOpaque() || material->GetWindEnabled())
				return false;
		}
		return true;
	}

	// Cached and uncached draws share shader and instance-stream selection.
	std::shared_ptr<Shader> ResolveMeshShader(const std::shared_ptr<Pass> &pass,
		const std::shared_ptr<Material> &material, const std::shared_ptr<Mesh> &mesh,
		bool billboard, bool shadowBit, bool instanced = false)
	{
		auto shader = instanced ? nullptr : material->GetShaderForPass(pass->GetRenderIndex());
		if (shader != nullptr)
			return shader;

		// MASK materials request the ALPHA_TEST shader variant so
		// the discard branch compiles only where it's needed.
		unsigned int textureFlags = material->GetTextureFlags();
		if (material->GetAlphaMode() == AlphaMode::MASK)
			textureFlags |= (unsigned int)ShaderTexture::ALPHA_TEST;
		// Shadow-receive variant when this draw's light casts
		// (transparent additive loop) -- the shadow samplers/compares
		// compile only into the *_shadow_shader variants.
		if (shadowBit)
			textureFlags |= (unsigned int)ShaderTexture::SHADOW;
		// Vegetation variant bits from the material flags / LOD tier.
		if (material->GetTwoSided())
			textureFlags |= (unsigned int)ShaderTexture::TWO_SIDED;
		if (material->GetWindEnabled())
			textureFlags |= (unsigned int)ShaderTexture::WIND;
		if (billboard)
			textureFlags |= (unsigned int)ShaderTexture::BILLBOARD |
				(unsigned int)ShaderTexture::TWO_SIDED |
				(unsigned int)ShaderTexture::ALPHA_TEST;
		if (instanced)
		{
			textureFlags |= (unsigned int)ShaderTexture::INSTANCED;
			if (InstancedMeshStreamer::Get().UseSSBO())
				textureFlags |= (unsigned int)ShaderTexture::INSTANCE_SSBO;
		}
		ShaderType shaderType = mesh->IsSkinnedMesh() ? ShaderType::SKINNED_MESH : ShaderType::STATIC_MESH;
		shader = pass->GetShader(shaderType, textureFlags);

		// Fall back in steps: first without the shadow bit, then
		// without wind (billboard/alpha combos stay intact), then
		// without the vegetation bits, then without alpha-test.
		// BILLBOARD is never dropped -- a billboard tier without its
		// shader is skipped.
		if (shader == nullptr && (textureFlags & (unsigned int)ShaderTexture::SHADOW))
			shader = pass->GetShader(shaderType,
				textureFlags & ~(unsigned int)ShaderTexture::SHADOW);
		if (shader == nullptr)
			shader = pass->GetShader(shaderType,
				textureFlags & ~(unsigned int)ShaderTexture::SHADOW & ~(unsigned int)ShaderTexture::WIND);
		if (shader == nullptr)
			shader = pass->GetShader(shaderType,
				textureFlags & ~(unsigned int)ShaderTexture::SHADOW &
					~(unsigned int)ShaderTexture::TWO_SIDED & ~(unsigned int)ShaderTexture::WIND);
		if (shader == nullptr && !billboard && !instanced)
			shader = pass->GetShader(shaderType,
				material->GetTextureFlags());
		return shader;
	}
}

	std::shared_ptr<Shader> PreZDepthShaders::Pick(bool skinned, bool alphaTest, bool wind) const
	{
		if (skinned) return Skin;
		if (alphaTest && wind) return AlphaTestWind;
		if (alphaTest) return AlphaTest;
		return wind ? Wind : Plain;
	}

	std::shared_ptr<Shader> PreZDepthShaders::PickInstanced(bool alphaTest, bool wind) const
	{
		if (alphaTest && wind) return InstAlphaTestWind;
		if (alphaTest) return InstAlphaTest;
		return wind ? InstWind : Inst;
	}

	DeferredPipeline::Ptr DeferredPipeline::Create(const std::string &name)
	{
		return std::make_shared<DeferredPipeline>(name);
	}

	DeferredPipeline::DeferredPipeline(const std::string &name)
		: Pipeline(name)
	{
		m_TypeIndex = typeid(DeferredPipeline);
		m_GeometryClusters = std::make_unique<ClusterRenderer>();
		SetSwitch(PipelineSwitch::CASCADED_SHADOW_MAP, true);
	}

	DeferredPipeline::~DeferredPipeline()
	{
		auto shader = std::move(m_ClusterAssignShader);
		auto lights = std::move(m_ClusterLightBuffer);
		auto counts = std::move(m_ClusterCountBuffer);
		auto indices = std::move(m_ClusterIndexBuffer);
		auto overflow = std::move(m_ClusterOverflowBuffer);
		if (shader == nullptr && lights == nullptr && counts == nullptr && indices == nullptr && overflow == nullptr)
			return;
		RenderThread::Get().EnqueueJob([shader, lights, counts, indices, overflow]() mutable {
			shader.reset();
			lights.reset();
			counts.reset();
			indices.reset();
			overflow.reset();
		});
	}

	void DeferredPipeline::LogClusterDiagnostics(std::uint64_t frameIndex, const FramePacket &packet) const
	{
		m_GeometryClusters->LogDiagnostics(frameIndex, packet);
		if (!packet.clusterAssignmentValid || m_ClusterCountBuffer == nullptr || m_ClusterLightBuffer == nullptr)
			return;

		RHIBufferReadbackRequest request;
		request.Buffer = m_ClusterCountBuffer;
		request.Size = m_ClusterCountBuffer->GetDesc().Size;
		RHIBufferReadbackResult countResult;
		if (!GRHIDevice->ReadbackBuffer(request, countResult) || countResult.Bytes.size() != request.Size)
		{
			FURYW << "Cluster lighting count readback failed";
			return;
		}
		std::vector<std::uint32_t> counts(ClusterGrid::COUNT);
		std::memcpy(counts.data(), countResult.Bytes.data(), request.Size);
		std::uint32_t total = 0;
		std::uint32_t nonzero = 0;
		std::uint32_t maximum = 0;
		for (std::uint32_t count : counts)
		{
			total += count;
			nonzero += count != 0 ? 1 : 0;
			maximum = std::max(maximum, count);
		}

		request.Buffer = m_ClusterLightBuffer;
		request.Size = std::min<std::size_t>(m_ClusterLightBuffer->GetDesc().Size, sizeof(ClusterLightUpload));
		RHIBufferReadbackResult lightResult;
		if (!GRHIDevice->ReadbackBuffer(request, lightResult) || lightResult.Bytes.size() != request.Size)
		{
			FURYW << "Cluster lighting data readback failed";
			return;
		}
		ClusterLightUpload light = {};
		std::memcpy(&light, lightResult.Bytes.data(), sizeof(light));
		FURYI << "Cluster lighting diagnostics frame=" << frameIndex
			<< " nonzero=" << nonzero << " total=" << total << " max=" << maximum
			<< " lightPos=" << light.positionRange.x << "," << light.positionRange.y << ","
			<< light.positionRange.z << " range=" << light.positionRange.w
			<< " color=" << light.colorIntensity.x << "," << light.colorIntensity.y << ","
			<< light.colorIntensity.z << " intensity=" << light.colorIntensity.w
			<< " params=" << light.params.x << "," << light.params.y << "," << light.params.z << "," << light.params.w;
	}

	void DeferredPipeline::ReadClusterLodStats(ClusterLodStats &out) const
	{
		m_GeometryClusters->ReadStats(out);
		if (out.unavailableReason.empty())
			return;
		if (const char *reason = ClusterLodBackendUnavailableReason())
			out.unavailableReason = reason;
		else if (out.fallbackInstances > 0 && out.instances == 0)
			out.unavailableReason = "all eligible instances used legacy fallback";
	}

	void DeferredPipeline::Serialize(Archive& ar)
	{
		Pipeline::Serialize(ar);
		bool cascaded = ar.IsLoading() ? true : IsSwitchOn(PipelineSwitch::CASCADED_SHADOW_MAP);
		ar << Optional("cascaded_shadow_map", cascaded);
		if (ar.IsLoading()) SetSwitch(PipelineSwitch::CASCADED_SHADOW_MAP, cascaded);
	}


	void DeferredPipeline::Execute(const std::shared_ptr<SceneManager> &sceneManager)
	{
		// Game thread: gather + stage. Execution (this same code path) runs
		// at the loop tail -- on the render thread when threaded, inline
		// on this thread when not.
		ASSERT_MSG(Pipeline::Active.get() == this, "Pipeline::Execute on a non-active pipeline");
		Console::Drain();
		auto &rt = RenderThread::Get();
		FramePacket *packet = rt.AcquirePacket();
		GatherFrame(sceneManager, *packet);
		rt.StagePacket(packet);
	}

	PacketUnit DeferredPipeline::ResolveUnit(const RenderUnit &unit)
	{
		PacketUnit out;
		auto &node = unit.node;
		out.nodeKey = static_cast<std::uint64_t>(reinterpret_cast<uintptr_t>(node.get()));
		out.worldMatrix = node->GetWorldMatrix();
		out.worldBounds = node->GetWorldAABB();
		out.worldPos = node->GetWorldPosition();

		// LOD selection lives at gather: the pass path draws what the
		// packet resolved (previously UpdateActiveLod ran per draw).
		auto render = node->GetComponent<MeshRender>();
		auto mesh = unit.mesh;
		auto material = unit.material;
		if (render)
		{
			render->UpdateActiveLod(m_CurrentCamera);
			mesh = render->GetActiveMesh();
			out.lodIndex = static_cast<int>(render->GetActiveLod());

			// Billboard terminal tier: quad submesh 0 with the mesh's
			// billboard material, and only for the first unit.
			auto baseMesh = render->GetMesh();
			if (baseMesh && baseMesh->IsLodBillboard(render->GetActiveLod()))
			{
				out.billboard = true;
				if (auto bbMat = baseMesh->GetBillboardMaterial())
					material = bbMat;
			}
		}
		if (render && material && AssetStreamingRuntime::Enabled())
		{
			float coverage = std::max(0.0f, std::min(1.0f, render->GetLastCoverage()));
			for (const auto& [name, texture] : material->GetTextures())
			{
				if (!texture || !texture->IsStreamed())
					continue;
				AssetResidency residency = AssetStreamingRuntime::Manager()->Residency(texture->GetStreamRegistration().key);
				uint32_t base = residency.residentLevels.empty() ? 0 : (uint32_t)residency.residentLevels.size() - 1;
				uint32_t desired = coverage >= 1.0f ? 0 : (uint32_t)std::lround((1.0f - coverage) * base);
				AssetStreamingRuntime::RecordTextureDemand(texture, desired, coverage, true,
					RenderThread::Get().CurrentFrameIndex(), Engine::GetTime());
			}
		}
		out.subMesh = out.billboard ? 0 : unit.subMesh;
		out.mesh = mesh;
		out.material = material;

		// Skinned palette copy: the draw binds these instead of reading
		// live Joint objects on the GL thread.
		if (mesh && mesh->IsSkinnedMesh())
		{
			unsigned int jointCount = mesh->GetJointCount();
			out.skinPalette.reserve(jointCount);
			for (unsigned int i = 0; i < jointCount; ++i)
			{
				auto joint = mesh->GetJointAt(i);
				out.skinPalette.push_back(joint ? joint->GetFinalMatrix() : Matrix4());
			}
		}
		return out;
	}

	void DeferredPipeline::GatherLightShadowPlan(const std::shared_ptr<SceneManager> &sceneManager,
		const std::shared_ptr<SceneNode> &lightNode, PacketLight &out, FramePacket &packet,
		const std::vector<std::shared_ptr<SceneNode>> *candidates)
	{
		auto light = lightNode->GetComponent<Light>();
		auto camComp = m_CurrentCamera->GetComponent<Camera>();
		if (!light || !light->GetCastShadows() || !camComp)
			return;

		Matrix4 lightMatrix;
		lightMatrix.Rotate(MathUtil::AxisRadToQuat(Vector4::XAxis, MathUtil::DegToRad * 90.0f));
		lightMatrix = lightMatrix * lightNode->GetInvertWorldMatrix();
		out.lightMatrix = lightMatrix;

		// Resolves one caster node list into packet casters (instanced
		// components become indirections into packet.instanced).
		auto resolveCasters = [&](const fury::SceneManager::SceneNodes &nodes,
			std::vector<PacketCaster> &outList)
		{
			for (auto &caster : nodes)
			{
				PacketCaster pc;
				pc.worldBounds = caster->GetWorldAABB();
				pc.worldMatrix = caster->GetWorldMatrix();
				if (auto imr = caster->GetComponent<InstancedMeshRender>())
				{
					// Ensure the instanced packet exists (casters can fall
					// outside the camera frustum, so they may be missing
					// from the query's instancedNodes).
					int found = -1;
					std::uint64_t key = static_cast<std::uint64_t>(reinterpret_cast<uintptr_t>(caster.get()));
					for (size_t k = 0; k < packet.instanced.size(); ++k)
					{
						if (packet.instanced[k].nodeKey == key)
						{
							found = static_cast<int>(k);
							break;
						}
					}
					if (found < 0)
					{
						if (auto caches = imr->SnapshotRenderCaches())
						{
							PacketInstanced pk;
							pk.nodeKey = key;
							pk.mesh = imr->GetMesh();
							for (unsigned int mi = 0; mi < imr->GetMaterialCount(); ++mi)
								pk.materials.push_back(imr->GetMaterial(mi));
							pk.castShadows = imr->GetCastShadows();
							pk.cullDistance = imr->GetCullDistance();
							pk.hierarchical = imr->GetHierarchical();
							pk.shadowLodTier = imr->GetShadowLodTier();
							pk.residentLods = AssetStreamingRuntime::ResolveMeshLods(pk.mesh);
							pk.aggregateAABB = caster->GetWorldAABB();
							pk.caches = caches;
							packet.instanced.push_back(std::move(pk));
							found = static_cast<int>(packet.instanced.size()) - 1;
						}
					}
					if (found >= 0)
						pc.instancedIndex = found;
					else
						continue;
					outList.push_back(std::move(pc));
					continue;
				}

				auto render = caster->GetComponent<MeshRender>();
				if (!render)
					continue;
				pc.mesh = PickShadowLodMesh(render->GetMesh());
				if (!pc.mesh)
					continue;
				unsigned int subCount = pc.mesh->GetSubMeshCount();
				if (subCount > 0)
				{
					for (unsigned int sm = 0; sm < subCount; ++sm)
						pc.materials.push_back(render->GetMaterial(sm));
				}
				else
				{
					pc.materials.push_back(render->GetMaterial());
				}
				pc.skinned = pc.mesh->IsSkinnedMesh();
				if (pc.skinned)
				{
					unsigned int jointCount = pc.mesh->GetJointCount();
					pc.skinPalette.reserve(jointCount);
					for (unsigned int i = 0; i < jointCount; ++i)
					{
						auto joint = pc.mesh->GetJointAt(i);
						pc.skinPalette.push_back(joint ? joint->GetFinalMatrix() : Matrix4());
					}
				}
				outList.push_back(std::move(pc));
			}
		};

		auto filterSplitCasters = [&](const Frustum &split, const fury::SceneManager::SceneNodes &candidates,
			fury::SceneManager::SceneNodes &splitNodes)
		{
			auto lightXY = [&](const std::array<Vector4, 8> &corners,
				float &minX, float &maxX, float &minY, float &maxY)
			{
				Vector4 p = lightMatrix.Multiply(corners[0]);
				minX = maxX = p.x;
				minY = maxY = p.y;
				for (size_t i = 1; i < corners.size(); ++i)
				{
					p = lightMatrix.Multiply(corners[i]);
					minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
					minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
				}
			};
			float minX, maxX, minY, maxY;
			lightXY(split.GetCurrentCorners(), minX, maxX, minY, maxY);
			splitNodes.clear();
			for (const auto &caster : candidates)
			{
				float casterMinX, casterMaxX, casterMinY, casterMaxY;
				lightXY(caster->GetWorldAABB().GetCorners(),
					casterMinX, casterMaxX, casterMinY, casterMaxY);
				// Z is covered by the crop; XY overlap includes off-camera casters.
				if (casterMaxX >= minX && casterMinX <= maxX
					&& casterMaxY >= minY && casterMinY <= maxY)
					splitNodes.push_back(caster);
			}
		};

		const bool useCascaded = IsSwitchOn(PipelineSwitch::CASCADED_SHADOW_MAP);
		if (out.type == LightType::DIRECTIONAL && useCascaded)
		{
			// Active split frusta from the packet's splits; storage keeps four layers.
			std::array<Frustum, 4> frustums;
			float curNear = camComp->GetNear();
			for (int i = 0; i < packet.csmSplitCount; i++)
			{
				frustums[i] = camComp->GetFrustum(curNear, out.csmSplits[i]);
				curNear = out.csmSplits[i];
			}

			BoxBounds casterBounds;
			casterBounds.SetInfinite(true);
			fury::SceneManager::SceneNodes casterAll;
			sceneManager->GetVisibleShadowCasters(casterBounds, casterAll);

			for (int i = 0; i < packet.csmSplitCount; i++)
			{
				fury::SceneManager::SceneNodes splitNodes;
				filterSplitCasters(frustums[i], casterAll, splitNodes);
				out.csmProj[i] = GetCropMatrix(lightMatrix, frustums[i], splitNodes);
				resolveCasters(splitNodes, out.csmCasters[i]);
			}

			// camera aabb widens split 0 with more possible casters
			if (packet.camera.hasShadowBounds)
			{
				fury::SceneManager::SceneNodes extra;
				sceneManager->GetVisibleShadowCasters(packet.camera.shadowBounds, extra, false);
				std::vector<PacketCaster> extraCasters;
				resolveCasters(extra, extraCasters);
				auto &dst = out.csmCasters[0];
				dst.insert(dst.end(), extraCasters.begin(), extraCasters.end());
			}
		}
		else if (out.type == LightType::DIRECTIONAL)
		{
			auto camFrustum = camComp->GetFrustum(camComp->GetNear(), camComp->GetShadowFar());
			fury::SceneManager::SceneNodes casterNodes;
			sceneManager->GetVisibleShadowCasters(camFrustum, casterNodes, false);
			if (packet.camera.hasShadowBounds)
				sceneManager->GetVisibleShadowCasters(packet.camera.shadowBounds, casterNodes, false);
			out.singleProj = GetCropMatrix(lightMatrix, camFrustum, casterNodes);
			resolveCasters(casterNodes, out.casters);
		}
		else if (out.type == LightType::POINT)
		{
			fury::SceneManager::SceneNodes queried;
			const fury::SceneManager::SceneNodes *casterNodes = candidates;
			if (casterNodes == nullptr)
			{
				SphereBounds lightSphere(out.worldPos, out.effectiveRadius);
				sceneManager->GetVisibleShadowCasters(lightSphere, queried);
				casterNodes = &queried;
			}
			if (!packet.shadowAtlasMode || out.shadowRefresh)
				resolveCasters(*casterNodes, out.casters);

			// per-face view matrices (right, left, top, bottom, back, front)
			static const Vector4 kDirs[6] = {
				Vector4(1.0f, 0.0f, 0.0f), Vector4(-1.0f, 0.0f, 0.0f),
				Vector4(0.0f, 1.0f, 0.0f), Vector4(0.0f, -1.0f, 0.0f),
				Vector4(0.0f, 0.0f, 1.0f), Vector4(0.0f, 0.0f, -1.0f)
			};
			static const Vector4 kUps[6] = {
				Vector4(0.0f, -1.0f, 0.0f), Vector4(0.0f, -1.0f, 0.0f),
				Vector4(0.0f, 0.0f, 1.0f), Vector4(0.0f, 0.0f, -1.0f),
				Vector4(0.0f, -1.0f, 0.0f), Vector4(0.0f, -1.0f, 0.0f)
			};
			for (int i = 0; i < 6; i++)
				out.cubeViews[i].LookAt(out.worldPos, out.worldPos + kDirs[i], kUps[i]);
		}
		else if (out.type == LightType::SPOT)
		{
			out.singleProj.PerspectiveFov(out.outterAngle, 1.0f, 1.0f, out.effectiveRadius);
			out.singleProj = Matrix4::DepthConvention(out.singleProj);

			fury::SceneManager::SceneNodes queried;
			const fury::SceneManager::SceneNodes *casterNodes = candidates;
			if (casterNodes == nullptr)
			{
				float queryAngle = out.outterAngle;
				if (packet.shadowAtlasMode && out.hasShadowTile)
				{
					const int size = ShadowTile::FaceSize(ShadowTileKind::SPOT, out.shadowTier);
					const float widen = static_cast<float>(size + 2 * ShadowTile::kGutter) / size;
					queryAngle = 2.0f * std::atan(std::tan(out.outterAngle * 0.5f) * widen);
				}
				Frustum frustum;
				frustum.Setup(queryAngle, 1.0f, 1.0f, out.effectiveRadius);
				frustum.Transform(lightMatrix.Inverse());
				sceneManager->GetVisibleRenderables(frustum, queried);
				casterNodes = &queried;
			}
			if (!packet.shadowAtlasMode || out.shadowRefresh)
				resolveCasters(*casterNodes, out.casters);
		}
	}

	void DeferredPipeline::ApplyShadowBudget(FramePacket &packet)
	{
		m_ShadowBudgetState = ShadowBudgetState();
		m_ShadowBudgetState.atlasMode = packet.shadowAtlasMode;

		int maxPoint = 4;
		int maxSpot = 4;
		if (Scene::Active && Scene::Active->GetRenderSettings())
		{
			const auto &rs = *Scene::Active->GetRenderSettings();
			maxPoint = rs.GetShadowMaxPoint();
			maxSpot = rs.GetShadowMaxSpot();
		}

		struct Candidate
		{
			unsigned int index;
			std::uint64_t key;
			float score;
		};
		std::vector<Candidate> points, spots;
		const float viewportH = static_cast<float>(packet.viewportH);
		const float focal = packet.camera.fov > 0.0f
			? viewportH / (2.0f * std::tan(packet.camera.fov * 0.5f)) : viewportH;
		for (unsigned int i = 0; i < packet.lights.size(); ++i)
		{
			PacketLight &light = packet.lights[i];
			if (!light.castShadows || light.type == LightType::DIRECTIONAL)
				continue;
			const Vector4 viewPos = packet.camera.invertWorldMatrix.Multiply(light.worldPos);
			const float viewDepth = std::max(-viewPos.z, std::max(packet.camera.nearClip, 1e-3f));
			const float pixels = std::min(light.effectiveRadius / viewDepth * focal, viewportH);
			float score = pixels * std::max(light.intensity, 1e-3f);
			if (m_ShadowBudgetedKeys.count(light.nodeKey) != 0)
				score *= 1.25f;
			light.shadowScore = score;
			light.shadowTier = ShadowAtlasPlanner::TierForPixelRadius(pixels, viewportH);
			(light.type == LightType::POINT ? points : spots).push_back({ i, light.nodeKey, score });
		}
		auto byRank = [](const Candidate &a, const Candidate &b) {
			if (a.score != b.score) return a.score > b.score;
			return a.key < b.key;
		};
		std::sort(points.begin(), points.end(), byRank);
		std::sort(spots.begin(), spots.end(), byRank);

		std::unordered_set<std::uint64_t> budgeted;
		auto apply = [&](const std::vector<Candidate> &candidates, int budget, int &budgetedCount) {
			for (std::size_t i = 0; i < candidates.size(); ++i)
			{
				if (static_cast<int>(i) < budget)
				{
					budgeted.insert(candidates[i].key);
					++budgetedCount;
				}
				else
				{
					packet.lights[candidates[i].index].castShadows = false;
					++m_ShadowBudgetState.unbudgeted;
				}
			}
		};
		apply(points, maxPoint, m_ShadowBudgetState.budgetedPoint);
		apply(spots, maxSpot, m_ShadowBudgetState.budgetedSpot);
		m_ShadowBudgetedKeys = std::move(budgeted);

		ApplyDominantDirectionalLight(packet);
	}

	void DeferredPipeline::PlanShadowAtlas(const std::shared_ptr<SceneManager> &sceneManager,
		const std::vector<std::shared_ptr<SceneNode>> &lightNodes, FramePacket &packet,
		std::vector<std::vector<std::shared_ptr<SceneNode>>> &casterCandidates)
	{
		casterCandidates.clear();
		casterCandidates.resize(packet.lights.size());
		std::unordered_map<std::uint64_t, unsigned int> lightIndices;
		std::vector<ShadowTileRequest> requests;
		auto hashValue = [](std::uint64_t &hash, std::uint64_t value) {
			hash ^= value;
			hash *= 1099511628211ull;
		};
		auto hashFloat = [&](std::uint64_t &hash, float value) {
			std::uint32_t bits;
			std::memcpy(&bits, &value, sizeof(bits));
			hashValue(hash, bits);
		};
		auto hashMatrix = [&](std::uint64_t &hash, const Matrix4 &matrix) {
			for (float value : matrix.Raw)
				hashFloat(hash, value);
		};

		for (unsigned int i = 0; i < packet.lights.size(); ++i)
		{
			PacketLight &light = packet.lights[i];
			if (!light.castShadows || light.type == LightType::DIRECTIONAL)
				continue;
			lightIndices[light.nodeKey] = i;
			ShadowTileRequest request;
			request.key = light.nodeKey;
			request.kind = light.type == LightType::POINT ? ShadowTileKind::POINT : ShadowTileKind::SPOT;
			request.tier = light.shadowTier;
			request.score = light.shadowScore;
			request.stateHash = 1469598103934665603ull;
			hashValue(request.stateHash, static_cast<std::uint64_t>(light.type));
			hashMatrix(request.stateHash, light.worldMatrix);
			hashFloat(request.stateHash, light.effectiveRadius);
			hashFloat(request.stateHash, light.innerAngle);
			hashFloat(request.stateHash, light.outterAngle);

			auto &nodes = casterCandidates[i];
			if (light.type == LightType::POINT)
			{
				SphereBounds bounds(light.worldPos, light.effectiveRadius);
				sceneManager->GetVisibleShadowCasters(bounds, nodes);
			}
			else
			{
				// Hash a tier-2-sized gutter superset; final tiers only narrow it.
				const int size = ShadowTile::FaceSize(ShadowTileKind::SPOT, ShadowTile::kMaxTier);
				const float widen = static_cast<float>(size + 2 * ShadowTile::kGutter) / size;
				const float queryAngle = std::min(2.0f * std::atan(std::tan(light.outterAngle * 0.5f) * widen),
					179.0f * MathUtil::DegToRad);
				Matrix4 lightMatrix;
				lightMatrix.Rotate(MathUtil::AxisRadToQuat(Vector4::XAxis, MathUtil::DegToRad * 90.0f));
				lightMatrix = lightMatrix * light.invertWorldMatrix;
				Frustum frustum;
				frustum.Setup(queryAngle, 1.0f, 1.0f, light.effectiveRadius);
				frustum.Transform(lightMatrix.Inverse());
				sceneManager->GetVisibleRenderables(frustum, nodes);
			}
			std::sort(nodes.begin(), nodes.end(), [](const auto &a, const auto &b) {
				return a.get() < b.get();
			});

			request.casterHash = 1469598103934665603ull;
			for (const auto &node : nodes)
			{
				hashValue(request.casterHash, reinterpret_cast<std::uintptr_t>(node.get()));
				hashMatrix(request.casterHash, node->GetWorldMatrix());
				if (auto instanced = node->GetComponent<InstancedMeshRender>())
				{
					hashValue(request.casterHash, reinterpret_cast<std::uintptr_t>(instanced->GetMesh().get()));
					auto caches = instanced->SnapshotRenderCaches();
					hashValue(request.casterHash, caches ? caches->version : 0);
					hashValue(request.casterHash, instanced->GetCastShadows() ? 1 : 0);
					continue;
				}
				auto render = node->GetComponent<MeshRender>();
				if (!render)
					continue;
				auto mesh = PickShadowLodMesh(render->GetMesh());
				hashValue(request.casterHash, reinterpret_cast<std::uintptr_t>(mesh.get()));
				request.skinnedCaster = request.skinnedCaster || (mesh && mesh->IsSkinnedMesh());
			}
			requests.push_back(request);
		}

		std::sort(requests.begin(), requests.end(), [](const ShadowTileRequest &a, const ShadowTileRequest &b) {
			if (a.score != b.score)
				return a.score > b.score;
			return a.key < b.key;
		});
		m_ShadowAtlasPlanner.Update(requests, packet.frameIndex, packet.shadowUpdateInterval);
		m_ShadowBudgetState.tilesRefreshed = m_ShadowAtlasPlanner.GetRefreshedCount();
		m_ShadowBudgetState.tilesDropped = static_cast<int>(m_ShadowAtlasPlanner.GetDropped().size());
		for (std::uint64_t key : m_ShadowAtlasPlanner.GetDropped())
		{
			auto it = lightIndices.find(key);
			if (it != lightIndices.end())
				packet.lights[it->second].castShadows = false;
			m_ShadowBudgetedKeys.erase(key);
		}
		for (const ShadowTile &tile : m_ShadowAtlasPlanner.GetTiles())
		{
			PacketLight &light = packet.lights[lightIndices[tile.key]];
			light.hasShadowTile = true;
			light.shadowExpandedRect = { tile.x, tile.y, tile.width, tile.height };
			light.shadowRect = { tile.x + ShadowTile::kGutter, tile.y + ShadowTile::kGutter,
				tile.width - 2 * ShadowTile::kGutter, tile.height - 2 * ShadowTile::kGutter };
			light.shadowTier = tile.tier;
			light.shadowRefresh = tile.refresh;
			light.shadowTileAge = packet.frameIndex - tile.lastRenderedFrame;
			m_ShadowBudgetState.lights.push_back({ light.name, static_cast<int>(light.type),
				tile.tier, light.shadowTileAge, tile.refresh });
		}
	}

	void DeferredPipeline::ApplyDominantDirectionalLight(FramePacket &packet)
	{
		std::string setting;
		if (Scene::Active && Scene::Active->GetRenderSettings())
			setting = Scene::Active->GetRenderSettings()->GetShadowDominantLight();

		std::vector<unsigned int> casting;
		std::vector<std::string> stateParts;
		std::string state = setting;
		for (unsigned int i = 0; i < packet.lights.size(); ++i)
		{
			const PacketLight &light = packet.lights[i];
			if (light.type != LightType::DIRECTIONAL || !light.castShadows)
				continue;
			casting.push_back(i);
			stateParts.push_back(light.name + ":" + std::to_string(light.intensity));
		}
		// Order-independent dedup key: octree traversal order can vary per frame.
		std::sort(stateParts.begin(), stateParts.end());
		for (const std::string &part : stateParts)
			state += "|" + part;

		int named = -1;
		int namedCount = 0;
		if (!setting.empty())
		{
			for (unsigned int index : casting)
			{
				if (packet.lights[index].name != setting)
					continue;
				named = static_cast<int>(index);
				++namedCount;
			}
		}

		int winner = -1;
		if (namedCount == 1)
			winner = named;
		else if (casting.size() == 1)
			winner = static_cast<int>(casting[0]);
		else if (!casting.empty())
		{
			winner = static_cast<int>(casting[0]);
			for (unsigned int index : casting)
				if (packet.lights[index].intensity > packet.lights[winner].intensity)
					winner = static_cast<int>(index);
		}

		if (winner >= 0)
			m_ShadowBudgetState.dominantLight = packet.lights[winner].name;
		for (unsigned int index : casting)
			if (static_cast<int>(index) != winner)
				packet.lights[index].castShadows = false;

		const bool ambiguous = setting.empty() && casting.size() > 1;
		const bool unresolved = !setting.empty() && namedCount != 1;
		if (!ambiguous && !unresolved)
			m_LastDominantLightState.clear();
		else if (state != m_LastDominantLightState)
		{
			m_LastDominantLightState = state;
			if (unresolved)
			{
				std::string reason;
				if (namedCount > 1)
					reason = std::to_string(namedCount) + " directional lights share that name";
				else if (auto root = Scene::Active ? Scene::Active->GetRootNode() : nullptr)
				{
					auto node = root->FindChildRecursively(setting);
					auto light = node ? node->GetComponent<Light>() : nullptr;
					if (!node)
						reason = "no node has that name";
					else if (!light || light->GetType() != LightType::DIRECTIONAL)
						reason = "that node is not a directional light";
					else
						reason = "shadows are disabled on that light";
				}
				FURYE << "Shadow: r.shadow.dominantLight names '" << setting << "' but " << reason << "; "
					<< (winner >= 0 ? "'" + packet.lights[winner].name + "' casts shadows by highest intensity"
						: std::string("no directional light casts shadows"));
			}
			else
			{
				FURYE << "Shadow: " << casting.size() << " directional lights cast shadows and r.shadow.dominantLight is empty; '"
					<< packet.lights[winner].name << "' casts shadows by highest intensity. Set r.shadow.dominantLight to choose one.";
			}
		}
	}

	int DeferredPipeline::GetLastLightCasterCount(const SceneNode &lightNode) const
	{
		const auto it = m_LastLightCasters.find(
			static_cast<std::uint64_t>(reinterpret_cast<uintptr_t>(&lightNode)));
		return it != m_LastLightCasters.end() ? it->second : -1;
	}

	void DeferredPipeline::GatherProbeVolumes(FramePacket &packet)
	{
		packet.probeVolumes.clear();
		if (!ConsoleFeatures::GIEnabled() || !packet.hdrMode || Scene::Active == nullptr || GRHIDevice == nullptr)
			return;
		std::uint32_t stableOrder = 0;
		std::function<void(const SceneNode::Ptr &)> walk = [&](const SceneNode::Ptr &node) {
			if (node == nullptr)
				return;
			auto volume = node->GetComponent<AdaptiveProbeVolume>();
			if (volume != nullptr && volume->GetEnabled())
			{
				auto asset = volume->GetAsset();
				if (asset != nullptr && asset->IsValid())
				{
					const ProbeVolumeData &data = asset->GetData();
					PacketProbeVolume out;
					out.boundsMin = data.Placement.BoundsMin;
					out.boundsMax = data.Placement.BoundsMax;
					out.globalOrigin = data.Placement.GlobalOrigin;
					out.minSpacing = data.Placement.MinSpacing;
					out.levelCount = data.Placement.LevelCount;
					out.atlasTiles = data.Placement.AtlasTiles;
					out.indirectionDimensions = data.Placement.IndirectionDimensions;
					out.normalBias = data.Settings.NormalBias;
					out.skyOcclusion = volume->GetSkyOcclusion();
					bool skyOcclusionOverride = false;
					if (ConsoleFeatures::GISkyOcclusionOverride(skyOcclusionOverride))
						out.skyOcclusion = skyOcclusionOverride;
					out.priority = volume->GetOverlapPriority();
					out.stableOrder = stableOrder++;
					out.debugMode = volume->GetDebugMode();
					int debugModeOverride = 0;
					if (ConsoleFeatures::GIDebugModeOverride(debugModeOverride))
						out.debugMode = static_cast<unsigned int>(debugModeOverride);
					out.resources = asset->GetGPUState();
					bool queue = false;
					{
						std::lock_guard<std::mutex> lock(out.resources->Mutex);
						queue = out.resources->Generation == nullptr && out.resources->Error.empty()
							&& !out.resources->UploadQueued;
						if (queue)
							out.resources->UploadQueued = true;
					}
					if (queue)
					{
						auto resources = out.resources;
						RenderThread::Get().EnqueueJob([resources]() {
							std::string error;
							auto generation = ProbeVolumeRHIGeneration::Upload(*resources->Data, error);
							std::lock_guard<std::mutex> lock(resources->Mutex);
							resources->Generation = generation;
							resources->Error = error;
							resources->UploadQueued = false;
							if (!error.empty())
								FURYW << "Probe volume GPU upload failed: " << error;
						});
					}
					packet.probeVolumes.push_back(out);
					const unsigned int mode = out.debugMode;
					if ((mode == 5 && !data.Placement.Bricks.empty()) ||
						(mode >= 6 && mode <= 9 && !data.Placement.UniqueProbes.empty() &&
							(mode != 9 || !data.SkyVisibility.empty())))
						packet.debug.probeOverlays.push_back({ out.resources, mode });
				}
			}
			for (unsigned int i = 0; i < node->GetChildCount(); ++i)
				walk(node->GetChildAt(i));
		};
		walk(Scene::Active->GetRootNode());
		std::sort(packet.probeVolumes.begin(), packet.probeVolumes.end(), [](const PacketProbeVolume &a, const PacketProbeVolume &b) {
			if (a.priority != b.priority)
				return a.priority > b.priority;
			const Vector4 aSize = a.boundsMax - a.boundsMin;
			const Vector4 bSize = b.boundsMax - b.boundsMin;
			const float aVolume = aSize.x * aSize.y * aSize.z;
			const float bVolume = bSize.x * bSize.y * bSize.z;
			if (aVolume != bVolume)
				return aVolume < bVolume;
			return a.stableOrder < b.stableOrder;
		});
	}

	void DeferredPipeline::GatherFrame(const std::shared_ptr<SceneManager> &sceneManager, FramePacket &packet)
	{
		FURY_ZONE_NAMED("GatherFrame");
		ASSERT_MSG(m_CurrentCamera != nullptr, "DeferredPipeline.m_CurrentCamera not found!");

		packet.Reset();
		packet.pipeline = Pipeline::Active;
		packet.frameIndex = RenderThread::Get().CurrentFrameIndex();
		packet.camera = BuildPacketCamera(m_CurrentCamera);

		// pre
		SortPassByIndex();
		// Deep pass snapshot: a mid-frame pipeline reload swaps the
		// manager's entries; the packet renders the passes it gathered.
		packet.sortedPasses.reserve(m_SortedPasses.size());
		for (const auto &passName : m_SortedPasses)
		{
			if (auto pass = m_EntityManager->Get<Pass>(passName))
				packet.sortedPasses.push_back(pass);
		}

		// Seed HDR / CSM / chain from the scene's renderSettings (pure CPU
		// state on the pipeline; the packet snapshots the results below).
		if (Scene::Active && Scene::Active->GetRenderSettings())
		{
			auto &rs = *Scene::Active->GetRenderSettings();
			ApplyRenderSettings(rs);
			packet.windParams = rs.GetWindParams();
			packet.clusterLodEnabled = rs.IsClusterLodEnabled();
			packet.clusterLodError = rs.GetClusterLodScreenError();
			packet.visibilityRequested = rs.IsVisibilityBufferEnabled();
			packet.visibilitySoftwareThreshold = rs.GetVisibilitySoftwareThreshold();
			packet.csmMapSize = rs.GetCsmMapSize();
			packet.csmSplitCount = rs.GetCsmSplitCount();
			rs.ComputeCsmSplits(packet.camera.nearClip, packet.camera.farClip, packet.csmSplits.data());
		}
		else
		{
			for (int i = 0; i < 4; i++)
				packet.csmSplits[i] = packet.camera.nearClip +
					(packet.camera.farClip - packet.camera.nearClip) * (i + 1) / 4.0f;
		}
		bool shadowMega = true;
		if (Scene::Active && Scene::Active->GetRenderSettings())
		{
			const auto &rs = *Scene::Active->GetRenderSettings();
			shadowMega = rs.IsShadowMega();
			packet.shadowAtlasSize = rs.GetShadowAtlasSize();
			packet.shadowUpdateInterval = rs.GetShadowUpdateInterval();
		}
		const RHIBackend backend = GRHIDevice ? GRHIDevice->GetBackend() : RHIBackend::OPENGL;
		const bool atlasBackend = backend == RHIBackend::METAL || backend == RHIBackend::VULKAN
			|| backend == RHIBackend::WEBGPU;
		packet.shadowAtlasMode = shadowMega && atlasBackend;
		if (m_ShadowAtlasScene != Scene::Active.get() || m_ShadowAtlasGatherMode != packet.shadowAtlasMode
			|| m_ShadowAtlasPlanner.GetAtlasSize() != packet.shadowAtlasSize)
			m_ShadowAtlasPlanner.Reset(packet.shadowAtlasSize);
		m_ShadowAtlasScene = Scene::Active.get();
		m_ShadowAtlasGatherMode = packet.shadowAtlasMode;
		packet.hdrMode = m_HDRMode;
		if (const char *enabled = std::getenv("FURY_CLUSTER_LOD"))
			packet.clusterLodEnabled = enabled[0] != '0';
		if (const char *error = std::getenv("FURY_CLUSTER_LOD_ERROR"))
		{
			const float value = std::strtof(error, nullptr);
			if (value >= 0.0f)
				packet.clusterLodError = value;
		}
		if (const char *enabled = std::getenv("FURY_VISIBILITY_BUFFER"))
			packet.visibilityRequested = enabled[0] != '0';
		if (const char *threshold = std::getenv("FURY_VISIBILITY_THRESHOLD"))
		{
			const float value = std::strtof(threshold, nullptr);
			if (value >= 1.0f)
				packet.visibilitySoftwareThreshold = value;
		}
		packet.chain = m_ActiveChain;
		packet.chainOverrides = m_ActiveChainOverrides;
		packet.switches = std::bitset<32>(static_cast<unsigned long>(m_Switches.to_ulong()));
		packet.engineTime = Engine::GetTime();
		InputUtil::Instance()->GetWindowSize(packet.windowW, packet.windowH);
		packet.renderTarget = m_RenderTarget;
		packet.viewportW = packet.windowW;
		packet.viewportH = packet.windowH;
		if (packet.renderTarget != nullptr && packet.renderTarget->IsAllocated())
		{
			packet.viewportW = packet.renderTarget->GetWidth();
			packet.viewportH = packet.renderTarget->GetHeight();
		}

		GatherProbeVolumes(packet);

		// find visible nodes
		auto query = RenderQuery::Create();
		{
			FURY_ZONE_NAMED("Culling");
			sceneManager->GetRenderQuery(packet.camera.frustum, packet.camera.worldPos, query);
			query->Sort(packet.camera.worldPos);
		}

		// resolve opaque/transparent units (LOD + billboard + palettes)
		{
			FURY_ZONE_NAMED("ResolveUnits");
			packet.opaqueUnits.reserve(query->opaqueUnits.size());
			std::unordered_map<std::uint64_t, std::size_t> clusterIndices;
			for (const auto &unit : query->opaqueUnits)
			{
				PacketUnit resolved = ResolveUnit(unit);
				const bool perspective = m_CurrentCamera->GetComponent<Camera>()->IsPerspective();
				if (GatherClusterEligible(unit.node, packet.clusterLodEnabled, perspective, packet.visibilityRequested))
				{
					auto render = unit.node->GetComponent<MeshRender>();
					const std::uint64_t key = static_cast<std::uint64_t>(reinterpret_cast<uintptr_t>(unit.node.get()));
					if (clusterIndices.find(key) == clusterIndices.end())
					{
						clusterIndices.emplace(key, packet.clusterInstances.size());
						PacketClusterInstance instance;
						instance.nodeKey = key;
						instance.nodeUuid = unit.node->GetUUID();
						instance.mesh = render->GetMesh();
						instance.worldMatrix = resolved.worldMatrix;
						instance.worldBounds = resolved.worldBounds;
						for (unsigned int i = 0; i < render->GetMaterialCount(); ++i)
							instance.materials.push_back(render->GetMaterial(i));
						packet.clusterInstances.push_back(std::move(instance));
					}
					continue;
				}
				if (resolved.mesh)
					packet.opaqueUnits.push_back(std::move(resolved));
			}
			packet.transparentUnits.reserve(query->transparentUnits.size());
			for (const auto &unit : query->transparentUnits)
			{
				PacketUnit resolved = ResolveUnit(unit);
				if (resolved.mesh)
					packet.transparentUnits.push_back(std::move(resolved));
			}
		}

		// lights + shadow plans
		{
			FURY_ZONE_NAMED("GatherLights");
			fury::SceneManager::SceneNodes lightNodes;
			lightNodes.reserve(query->lightNodes.size());
			for (const auto &node : query->lightNodes)
			{
				auto light = node->GetComponent<Light>();
				if (!light)
					continue;
				PacketLight pl;
				pl.nodeKey = static_cast<std::uint64_t>(reinterpret_cast<uintptr_t>(node.get()));
				pl.name = node->GetName();
				pl.type = light->GetType();
				pl.color = light->GetColor();
				pl.intensity = light->GetIntensity();
				pl.innerAngle = light->GetInnerAngle();
				pl.outterAngle = light->GetOutterAngle();
				pl.falloff = light->GetFalloff();
				pl.radius = light->GetRadius();
				pl.effectiveRadius = light->GetEffectiveRadius();
				pl.castShadows = light->GetCastShadows();
				pl.worldMatrix = node->GetWorldMatrix();
				pl.invertWorldMatrix = node->GetInvertWorldMatrix();
				pl.worldPos = node->GetWorldPosition();
				pl.worldDir = pl.worldMatrix.Multiply(Vector4(0, -1, 0, 0)).Normalized();
				pl.volumeMesh = light->GetMesh();
				pl.csmMapSize = packet.csmMapSize;
				pl.csmSplits = packet.csmSplits;
				packet.lights.push_back(std::move(pl));
				lightNodes.push_back(node);
			}

			ApplyShadowBudget(packet);

			std::vector<fury::SceneManager::SceneNodes> atlasCandidates;
			if (packet.shadowAtlasMode)
				PlanShadowAtlas(sceneManager, lightNodes, packet, atlasCandidates);

			m_LastLightCasters.clear();
			for (std::size_t i = 0; i < packet.lights.size(); ++i)
			{
				auto &pl = packet.lights[i];
				if (pl.castShadows)
					GatherLightShadowPlan(sceneManager, lightNodes[i], pl, packet,
						packet.shadowAtlasMode && pl.type != LightType::DIRECTIONAL ? &atlasCandidates[i] : nullptr);
				int casters = static_cast<int>(pl.casters.size());
				for (const auto &split : pl.csmCasters)
					casters += static_cast<int>(split.size());
				if (packet.shadowAtlasMode && pl.type != LightType::DIRECTIONAL && !pl.shadowRefresh)
					casters = -1;
				m_LastLightCasters[pl.nodeKey] = casters;
				if (pl.type != LightType::DIRECTIONAL)
					packet.localLightIndices.push_back(static_cast<unsigned int>(i));
			}
			m_FrameGatherStats.lights = static_cast<int>(packet.lights.size());
			m_FrameGatherStats.opaqueUnits = static_cast<int>(packet.opaqueUnits.size());
			m_FrameGatherStats.transparentUnits = static_cast<int>(packet.transparentUnits.size());
		}

		// instanced components (camera-frustum list; shadow-only casters
		// are appended by GatherLightShadowPlan above)
		{
			FURY_ZONE_NAMED("GatherInstanced");
			for (const auto &node : query->instancedNodes)
			{
				auto imr = node->GetComponent<InstancedMeshRender>();
				if (!imr || !imr->GetRenderable())
					continue;
				std::uint64_t key = static_cast<std::uint64_t>(reinterpret_cast<uintptr_t>(node.get()));
				PacketInstanced* existingPacket = nullptr;
				for (auto &existing : packet.instanced)
					if (existing.nodeKey == key) { existingPacket = &existing; break; }
				if (existingPacket)
				{
					RecordInstancedStreamingDemand(*existingPacket, packet.camera, packet.frameIndex, packet.engineTime);
					existingPacket->residentLods = AssetStreamingRuntime::ResolveMeshLods(existingPacket->mesh);
					continue;
				}
				auto caches = imr->SnapshotRenderCaches();
				if (!caches)
					continue;
				PacketInstanced pk;
				pk.nodeKey = key;
				pk.mesh = imr->GetMesh();
				for (unsigned int mi = 0; mi < imr->GetMaterialCount(); ++mi)
					pk.materials.push_back(imr->GetMaterial(mi));
				pk.castShadows = imr->GetCastShadows();
				pk.cullDistance = imr->GetCullDistance();
				pk.hierarchical = imr->GetHierarchical();
				pk.shadowLodTier = imr->GetShadowLodTier();
				pk.aggregateAABB = node->GetWorldAABB();
				pk.caches = caches;
				RecordInstancedStreamingDemand(pk, packet.camera, packet.frameIndex, packet.engineTime);
				pk.residentLods = AssetStreamingRuntime::ResolveMeshLods(pk.mesh);
				packet.instanced.push_back(std::move(pk));
			}
		}

		// particles: bake billboards into the parity buffer + resolve
		{
			FURY_ZONE_NAMED("GatherParticles");
			for (const auto &node : query->particleNodes)
			{
				auto pr = node->GetComponent<ParticleRenderer>();
				if (!pr)
					continue;
				PacketParticles pp;
				if (pr->GatherPacket(pp, packet.camera, packet.frameIndex) > 0)
					packet.particles.push_back(std::move(pp));
			}
		}

		// oceans: camera-follow snap on the game thread, piece snapshot out
		for (const auto &node : query->oceanNodes)
		{
			auto ocean = node->GetComponent<OceanComponent>();
			if (!ocean)
				continue;
			ocean->UpdateCameraFollow(packet.camera.worldPos);
			PacketOcean po;
			po.nodeKey = static_cast<std::uint64_t>(reinterpret_cast<uintptr_t>(node.get()));
			po.nodePos = node->GetWorldPosition();
			po.waterLevel = ocean->GetWaterLevel();
			po.waveTime = ocean->GetWaveTime();
			po.roughness = ocean->GetRoughness();
			po.normalStrength = ocean->GetNormalStrength();
			po.foamAmount = ocean->GetFoamAmount();
			po.shoreFoamDepthCm = ocean->GetShoreFoamDepthCm();
			po.windSpeed = ocean->GetWindSpeed();
			po.skirtRadiusCm = ocean->GetSkirtRadiusCm();
			po.absorb = ocean->GetAbsorbColor();
			po.scatter = ocean->GetScatterColor();
			po.fadeRanges = ocean->GetFadeRanges();
			po.debugView = ocean->GetDebugView();
			po.finite = ocean->GetMode() == OceanComponent::Mode::Finite;
			po.waves = ocean->GetWaves();
			if (po.finite)
			{
				po.finiteMesh = ocean->GetFiniteMesh();
			}
			else
			{
				for (const auto &piece : ocean->GetRingPieces())
				{
					PacketOceanPiece pp;
					pp.mesh = piece.MeshPtr;
					pp.origin = piece.Origin;
					pp.yOffset = piece.YOffset;
					pp.isSkirt = piece.IsSkirt;
					po.pieces.push_back(std::move(pp));
				}
			}
			packet.oceans.push_back(std::move(po));
		}

		// sky
		if (auto sky = SkyAtmosphere::GetActive())
		{
			packet.sky.valid = true;
			packet.sky.enabled = sky->GetEnabled();
			packet.sky.owner = sky;
			packet.sky.params = sky->GatherSkyParams(packet.camera.worldPos.y);
			sky->SnapshotRenderTextures(packet.sky);
		}

		// debug snapshots (only when a debug switch is on)
		if (IsSwitchOn({ PipelineSwitch::CUSTOM_BOUNDS, PipelineSwitch::LIGHT_BOUNDS,
			PipelineSwitch::MESH_BOUNDS, PipelineSwitch::OCTREE_BOUNDS,
			PipelineSwitch::EDITOR_GRID }, true))
		{
			if (IsSwitchOn(PipelineSwitch::MESH_BOUNDS))
				for (const auto &node : query->renderableNodes)
					packet.debug.meshBounds.push_back(node->GetWorldAABB());
			if (IsSwitchOn(PipelineSwitch::CUSTOM_BOUNDS))
			{
				packet.debug.customBoxes = m_DebugBoxBounds;
				packet.debug.customFrusta = m_DebugFrustum;
			}
			if (IsSwitchOn(PipelineSwitch::OCTREE_BOUNDS) && Scene::Active)
			{
				if (auto tree = std::dynamic_pointer_cast<OcTree>(Scene::Active->GetSceneManager()))
					tree->CollectDebugBounds(packet.debug.octreeBounds);
			}
		}
		if (IsSwitchOn(PipelineSwitch::BUOYANCY_DEBUG) &&
			PhysicsWorld::Exists() &&
			!PhysicsWorld::Instance()->GetBuoyancies().empty())
		{
			bool simulating = PhysicsWorld::Instance()->IsSimulationEnabled();
			for (const auto &weak : PhysicsWorld::Instance()->GetBuoyancies())
			{
				auto buoyancy = weak.lock();
				if (!buoyancy)
					continue;
				auto node = buoyancy->GetOwner();
				if (!node)
					continue;
				Matrix4 world = node->GetWorldMatrix();
				const auto &points = buoyancy->GetFloatPoints();
				for (unsigned int i = 0; i < points.size(); i++)
				{
					PacketDebug::BuoyMark mark;
					mark.center = world.Multiply(points[i].Offset);
					mark.radius = points[i].Radius;
					mark.color = Color(0.2f, 0.8f, 0.9f, 1.0f);
					if (simulating)
					{
						float s = buoyancy->GetLastSubmersion(i);
						mark.color = Color(0.2f + 0.75f * s, 0.9f - 0.65f * s, 0.2f, 1.0f);
					}
					packet.debug.buoyMarks.push_back(mark);
				}
			}
		}
	}

	bool DeferredPipeline::EnsureClusterResources(const FramePacket &packet)
	{
		FURY_RHI_THREAD_GUARD();
		int pointShadows = 0;
		int spotShadows = 0;
		for (unsigned int lightIndex : packet.localLightIndices)
		{
			const auto &light = packet.lights[lightIndex];
			if (!light.castShadows) continue;
			if (light.type == LightType::POINT) ++pointShadows;
			else if (light.type == LightType::SPOT) ++spotShadows;
		}
		if (!packet.shadowAtlasMode
			&& (pointShadows > ClusterGrid::MAX_POINT_SHADOWS || spotShadows > ClusterGrid::MAX_SPOT_SHADOWS))
			return false;
		const size_t lightBytes = std::max<size_t>(packet.localLightIndices.size(), 1) * sizeof(ClusterLightUpload);
		auto clusteredShader = GetShaderByName(packet.shadowAtlasMode ? "clustered_atlas_shader" : "clustered_lighting_shader");
		if (m_ClusterResourcesValid && clusteredShader != nullptr && !clusteredShader->GetDirty()
			&& m_ClusterLightBuffer != nullptr && m_ClusterLightBuffer->GetDesc().Size >= lightBytes)
			return true;
		if (GRHIDevice == nullptr)
			return false;
		if (m_ClusterAssignShader == nullptr)
		{
			m_ClusterAssignShader = Shader::Create("cluster_assign_shader", ShaderType::OTHER);
			if (!m_ClusterAssignShader->LoadAndCompileCompute(
				FileUtil::GetAbsPath("Resource/Shader/ClusterAssign.glsl")) || m_ClusterAssignShader->GetDirty())
				return false;
		}
		auto createBuffer = [](const char *name, size_t size, RHIBufferUsage usage) {
			RHIBufferDesc desc;
			desc.Name = name;
			desc.Type = RHIBufferType::STORAGE;
			desc.Usage = usage;
			desc.Size = size;
			desc.Stride = sizeof(std::uint32_t);
			return GRHIDevice->CreateBuffer(desc);
		};
		if (m_ClusterCountBuffer == nullptr)
			m_ClusterCountBuffer = createBuffer("cluster_counts", ClusterGrid::COUNT * sizeof(std::uint32_t), RHIBufferUsage::DYNAMIC);
		if (m_ClusterIndexBuffer == nullptr)
			m_ClusterIndexBuffer = createBuffer("cluster_indices", ClusterGrid::COUNT * ClusterGrid::MAX_LIGHTS * sizeof(std::uint32_t), RHIBufferUsage::STATIC);
		if (m_ClusterOverflowBuffer == nullptr)
			m_ClusterOverflowBuffer = createBuffer("cluster_overflow", sizeof(std::uint32_t), RHIBufferUsage::DYNAMIC);
		if (m_ClusterLightBuffer == nullptr || m_ClusterLightBuffer->GetDesc().Size < lightBytes)
			m_ClusterLightBuffer = createBuffer("cluster_lights", lightBytes, RHIBufferUsage::DYNAMIC);
		m_ClusterResourcesValid = m_ClusterAssignShader != nullptr && !m_ClusterAssignShader->GetDirty()
			&& clusteredShader != nullptr && !clusteredShader->GetDirty()
			&& m_ClusterLightBuffer != nullptr && m_ClusterCountBuffer != nullptr
			&& m_ClusterIndexBuffer != nullptr && m_ClusterOverflowBuffer != nullptr;
		return m_ClusterResourcesValid;
	}

	void DeferredPipeline::AssignClusters(FramePacket &packet)
	{
		FURY_ZONE_NAMED("AssignClusters");
		const auto benchStart = std::chrono::steady_clock::now();
		m_LastClusterAssignMs = 0.0;
		m_ClusterLights.clear();
		m_ClusterLights.reserve(packet.localLightIndices.size());
		constexpr float pi = 3.141592653f;
		int pointShadowSlot = 0;
		int spotShadowSlot = 0;
		for (unsigned int lightIndex : packet.localLightIndices)
		{
			const auto &light = packet.lights[lightIndex];
			const Vector4 viewPos = packet.camera.invertWorldMatrix.Multiply(light.worldPos);
			Vector4 viewDir = packet.camera.invertWorldMatrix.Multiply(Vector4(light.worldDir, 0.0f));
			if (viewDir.SquareLength() == 0.0f) viewDir = Vector4(0.0f, -1.0f, 0.0f, 0.0f);
			viewDir.Normalize();
			ClusterLightUpload upload;
			// Vector4 assignment resets w, so packed scalar fields are set explicitly.
			upload.positionRange = Vector4(viewPos, light.effectiveRadius);
			upload.positionRange.w = light.effectiveRadius;
			upload.directionCosOuter = Vector4(viewDir, std::cos(light.outterAngle * 0.5f));
			upload.directionCosOuter.w = std::cos(light.outterAngle * 0.5f);
			upload.colorIntensity = Vector4(light.color.r / pi, light.color.g / pi, light.color.b / pi, light.intensity);
			upload.colorIntensity.w = light.intensity;
			upload.params = Vector4(std::cos(light.innerAngle * 0.5f), light.falloff, -1.0f,
				static_cast<float>(light.type));
			upload.params.w = static_cast<float>(light.type);
			upload.shadowRect = light.hasShadowTile ? light.shadowRect.ToUV(packet.shadowAtlasSize) : Vector4();
			if (light.castShadows && light.type == LightType::POINT)
				upload.params.z = static_cast<float>(pointShadowSlot++);
			else if (light.castShadows && light.type == LightType::SPOT)
				upload.params.z = static_cast<float>(spotShadowSlot++);
			m_ClusterLights.push_back(upload);
		}
		if (!m_ClusterLights.empty())
			GRHIDevice->UpdateBuffer(m_ClusterLightBuffer, m_ClusterLights.data(),
				m_ClusterLights.size() * sizeof(ClusterLightUpload));

		auto *cmd = Cmd();
		cmd->ClearStorageBuffer(m_ClusterCountBuffer);
		cmd->ClearStorageBuffer(m_ClusterOverflowBuffer);
		cmd->Barrier();
		m_ClusterAssignShader->Bind();
		cmd->SetStorageBufferNamed("ClusterLightBuffer", 0, m_ClusterLightBuffer);
		cmd->SetStorageBufferNamed("ClusterCountBuffer", 1, m_ClusterCountBuffer);
		cmd->SetStorageBufferNamed("ClusterIndexBuffer", 2, m_ClusterIndexBuffer);
		cmd->SetStorageBufferNamed("ClusterOverflowBuffer", 3, m_ClusterOverflowBuffer);
		m_ClusterAssignShader->BindInt("u_cluster_light_count", static_cast<int>(m_ClusterLights.size()));
		m_ClusterAssignShader->BindFloat("u_cluster_near_far", packet.camera.nearClip, packet.camera.farClip);
		const float tanY = std::tan(packet.camera.fov * 0.5f);
		const float aspect = packet.viewportH > 0 ? static_cast<float>(packet.viewportW) / packet.viewportH : 1.0f;
		m_ClusterAssignShader->BindFloat("u_cluster_tan_half_fov", tanY * aspect, tanY);
		m_ClusterAssignShader->DispatchCompute((ClusterGrid::COUNT + 63) / 64, 1, 1);
		m_ClusterAssignShader->ComputeBarrier();
		if (kClusterBench)
			m_LastClusterAssignMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - benchStart).count();
	}

	bool DeferredPipeline::EnsureShadowAtlas(int size)
	{
		FURY_RHI_THREAD_GUARD();
		if (size <= 0)
			return false;
		if (m_ShadowAtlas && m_ShadowAtlasSize == size && m_ShadowAtlas->GetRHITexture())
			return true;

		m_ShadowAtlas = Texture::Create("shadow_atlas");
		m_ShadowAtlas->SetFilterMode(FilterMode::NEAREST);
		m_ShadowAtlas->SetWrapMode(WrapMode::CLAMP_TO_EDGE);
		m_ShadowAtlas->CreateEmpty(size, size, 0, TextureFormat::DEPTH24, TextureType::TEXTURE_2D);
		m_ShadowAtlasSize = size;
		if (!m_ShadowAtlas->GetRHITexture())
			return false;

		m_SharedPass->RemoveAllTextures();
		m_SharedPass->AddTexture(m_ShadowAtlas, false);
		m_SharedPass->SetClearMode(ClearMode::DEPTH);
		m_SharedPass->SetClearColor(Color::White);
		m_SharedPass->SetDepthWrite(true);
		auto *cmd = Cmd();
		cmd->SetDepthState(CompareMode::ALWAYS, true, true);
		m_SharedPass->Bind(true);
		m_SharedPass->UnBind();
		return true;
	}

	void DeferredPipeline::DrawShadowAtlas(FramePacket &packet)
	{
		FURY_ZONE_NAMED("DrawShadowAtlas");
		for (auto &texture : m_ClusterPointShadows) texture.reset();
		for (auto &texture : m_ClusterSpotShadows) texture.reset();
		for (auto &matrix : m_ClusterSpotShadowMatrices) matrix = Matrix4();
		bool anyRefresh = false;
		for (unsigned int lightIndex : packet.localLightIndices)
		{
			auto &light = packet.lights[lightIndex];
			if (!light.castShadows || !light.hasShadowTile)
				continue;
			auto &result = packet.shadowResults[lightIndex];
			result.texture = m_ShadowAtlas;
			result.shadowRect = light.shadowRect;
			result.shadowExpandedRect = light.shadowExpandedRect;
			result.shadowTier = light.shadowTier;
			result.shadowTileAge = light.shadowTileAge;
			result.hasShadowTile = true;
			anyRefresh = anyRefresh || light.shadowRefresh;
			if (light.type == LightType::POINT)
				result.single = packet.camera.worldMatrix;
			else if (light.type == LightType::SPOT && !light.shadowRefresh)
				result.single = DrawSpotLightShadowAtlasTile(packet, lightIndex);
		}
		if (!anyRefresh)
		{
			int spotSlot = 0;
			for (unsigned int lightIndex : packet.localLightIndices)
			{
				const auto &light = packet.lights[lightIndex];
				if (light.castShadows && light.type == LightType::SPOT && spotSlot < static_cast<int>(m_ClusterSpotShadowMatrices.size()))
					m_ClusterSpotShadowMatrices[spotSlot++] = packet.shadowResults[lightIndex].single;
			}
			return;
		}

		auto clearShader = GetShaderByName("shadow_tile_clear_shader");
		if (clearShader == nullptr)
		{
			for (unsigned int lightIndex : packet.localLightIndices)
			{
				packet.lights[lightIndex].castShadows = false;
				packet.shadowResults[lightIndex] = FramePacket::ShadowResult();
			}
			return;
		}

		m_SharedPass->RemoveAllTextures();
		m_SharedPass->AddTexture(m_ShadowAtlas, false);
		m_SharedPass->SetBlendMode(BlendMode::REPLACE);
		m_SharedPass->SetClearMode(ClearMode::NONE);
		m_SharedPass->SetCompareMode(CompareMode::LESS);
		m_SharedPass->SetCullMode(CullMode::BACK);
		m_SharedPass->SetDepthWrite(true);
		m_SharedPass->Bind(false);
		auto *cmd = Cmd();
		cmd->SetDepthBias(0.0f, 0.0f);
		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::ALWAYS, true, true, CullMode::NONE);
		clearShader->Bind();
		auto quad = MeshUtil::GetUnitQuad();
		clearShader->BindMesh(quad);
		for (unsigned int lightIndex : packet.localLightIndices)
		{
			const auto &light = packet.lights[lightIndex];
			if (!light.castShadows || !light.hasShadowTile || !light.shadowRefresh)
				continue;
			const auto &rect = light.shadowExpandedRect;
			cmd->SetViewport(rect.x, rect.y, rect.width, rect.height);
			cmd->SetScissor(true, rect.x, rect.y, rect.width, rect.height);
			cmd->DrawIndexed(static_cast<unsigned int>(quad->GetIndexCount()));
			RenderUtil::Instance()->IncreaseDrawCall();
		}
		clearShader->UnBind();

		int spotSlot = 0;
		for (unsigned int lightIndex : packet.localLightIndices)
		{
			auto &light = packet.lights[lightIndex];
			if (!light.castShadows || !light.hasShadowTile)
				continue;
			auto &result = packet.shadowResults[lightIndex];
			if (light.shadowRefresh)
			{
				if (light.type == LightType::POINT)
					result.single = DrawPointLightShadowAtlasTile(packet, lightIndex);
				else if (light.type == LightType::SPOT)
					result.single = DrawSpotLightShadowAtlasTile(packet, lightIndex);
			}
			if (light.type == LightType::SPOT && spotSlot < static_cast<int>(m_ClusterSpotShadowMatrices.size()))
				m_ClusterSpotShadowMatrices[spotSlot++] = result.single;
		}
		cmd->SetDepthBias(0.0f, 0.0f);
		cmd->SetScissor(false, 0, 0, m_ShadowAtlasSize, m_ShadowAtlasSize);
		cmd->SetViewport(0, 0, m_ShadowAtlasSize, m_ShadowAtlasSize);
		m_SharedPass->UnBind();
	}

	void DeferredPipeline::DrawLocalLightShadows(FramePacket &packet)
	{
		if (packet.shadowAtlasMode)
		{
			DrawShadowAtlas(packet);
			return;
		}
		for (auto &texture : m_ClusterPointShadows) texture.reset();
		for (auto &texture : m_ClusterSpotShadows) texture.reset();
		for (auto &matrix : m_ClusterSpotShadowMatrices) matrix = Matrix4();
		int pointSlot = 0;
		int spotSlot = 0;
		for (unsigned int lightIndex : packet.localLightIndices)
		{
			const auto &light = packet.lights[lightIndex];
			if (!light.castShadows) continue;
			if (light.type == LightType::POINT)
			{
				auto shadowData = DrawPointLightShadowMap(packet, lightIndex);
				packet.frameShadowTemps.push_back(shadowData.first);
				packet.shadowResults[lightIndex].texture = shadowData.first;
				packet.shadowResults[lightIndex].single = shadowData.second;
				m_ClusterPointShadows[pointSlot++] = shadowData.first;
			}
			else if (light.type == LightType::SPOT)
			{
				auto shadowData = DrawSpotLightShadowMap(packet, lightIndex);
				packet.frameShadowTemps.push_back(shadowData.first);
				packet.shadowResults[lightIndex].texture = shadowData.first;
				packet.shadowResults[lightIndex].single = shadowData.second;
				m_ClusterSpotShadows[spotSlot] = shadowData.first;
				m_ClusterSpotShadowMatrices[spotSlot] = shadowData.second;
				++spotSlot;
			}
		}
	}

	void DeferredPipeline::DrawClusteredLights(const std::shared_ptr<Pass> &pass, FramePacket &packet)
	{
		auto shader = GetShaderByName(packet.shadowAtlasMode ? "clustered_atlas_shader" : "clustered_lighting_shader");
		if (shader == nullptr || shader->GetDirty()) return;
		pass->Bind(false);
		shader->Bind();
		shader->BindCameraData(packet.camera);
		shader->BindMatrix("camera_world", &packet.camera.worldMatrix.Raw[0]);
		shader->BindFloat("u_cluster_viewport", static_cast<float>(packet.viewportW), static_cast<float>(packet.viewportH));
		shader->BindFloat("u_cluster_near_far", packet.camera.nearClip, packet.camera.farClip);
		for (unsigned int i = 0; i < pass->GetTextureCount(true); ++i)
		{
			auto texture = pass->GetTextureAt(i, true);
			shader->BindTexture(texture->GetName(), texture);
		}
		auto *cmd = Cmd();
		cmd->SetStorageBufferNamed("ClusterLightBuffer", 0, m_ClusterLightBuffer);
		cmd->SetStorageBufferNamed("ClusterCountBuffer", 1, m_ClusterCountBuffer);
		cmd->SetStorageBufferNamed("ClusterIndexBuffer", 2, m_ClusterIndexBuffer);
		if (packet.shadowAtlasMode)
		{
			shader->BindTexture("u_shadow_atlas", m_ShadowAtlas ? m_ShadowAtlas : GetDummyTexture2D());
			shader->BindMatrices("u_spot_shadow_matrix", static_cast<int>(m_ClusterSpotShadowMatrices.size()),
				m_ClusterSpotShadowMatrices.data());
		}
		else
		{
			for (int i = 0; i < ClusterGrid::MAX_POINT_SHADOWS; ++i)
			{
				const std::string name = "u_point_shadow[" + std::to_string(i) + "]";
				shader->BindTexture(name, m_ClusterPointShadows[i] != nullptr ? m_ClusterPointShadows[i] : GetDummyCubeTexture());
			}
			for (int i = 0; i < ClusterGrid::MAX_SPOT_SHADOWS; ++i)
			{
				const std::string name = "u_spot_shadow[" + std::to_string(i) + "]";
				shader->BindTexture(name, m_ClusterSpotShadows[i] != nullptr ? m_ClusterSpotShadows[i] : GetDummyTexture2D());
			}
			shader->BindMatrices("u_spot_shadow_matrix", ClusterGrid::MAX_SPOT_SHADOWS, m_ClusterSpotShadowMatrices.data());
		}
		auto mesh = MeshUtil::GetUnitQuad();
		shader->BindMesh(mesh);
		cmd->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));
		shader->UnBind();
		RenderUtil::Instance()->IncreaseDrawCall();
		for (size_t i = 0; i < packet.localLightIndices.size(); ++i)
			RenderUtil::Instance()->IncreaseLightCount();
	}

	void DeferredPipeline::UpdateClusterStats(FramePacket &packet)
	{
		std::vector<ClusterGrid::ReferenceLight> lights;
		lights.reserve(m_ClusterLights.size());
		for (const auto &upload : m_ClusterLights)
		{
			ClusterGrid::ReferenceLight light;
			light.position = upload.positionRange;
			light.direction = upload.directionCosOuter;
			light.range = upload.positionRange.w;
			light.cosOuter = upload.directionCosOuter.w;
			light.spot = upload.params.w >= 1.5f;
			lights.push_back(light);
		}
		const float tanY = std::tan(packet.camera.fov * 0.5f);
		const float aspect = packet.viewportH > 0 ? static_cast<float>(packet.viewportW) / packet.viewportH : 1.0f;
		int maxCount = 0;
		int overflowCount = 0;
		for (int z = 0; z < ClusterGrid::SLICES_Z; ++z)
			for (int y = 0; y < ClusterGrid::TILES_Y; ++y)
				for (int x = 0; x < ClusterGrid::TILES_X; ++x)
				{
					Vector4 boxMin;
					Vector4 boxMax;
					ClusterGrid::Bounds(x, y, z, packet.camera.nearClip, packet.camera.farClip,
						tanY * aspect, tanY, boxMin, boxMax);
					int overflow = 0;
					const int count = ClusterGrid::AssignLights(lights, boxMin, boxMax, nullptr, overflow);
					maxCount = std::max(maxCount, count);
					overflowCount += overflow;
				}
		m_ClusterMaxLightCount = maxCount;
		m_ClusterOverflowCount = overflowCount;
		static int lastOverflow = 0;
		if (overflowCount > 0 && overflowCount != lastOverflow)
			FURYW << "Cluster light assignment overflow: " << overflowCount << " entries dropped (cap "
				<< ClusterGrid::MAX_LIGHTS << " per cluster)";
		lastOverflow = overflowCount;
	}

	void DeferredPipeline::DrawClusterDebugView(bool countView, FramePacket &packet)
	{
		if (!packet.clusterAssignmentValid)
		{
			m_ClusterMaxLightCount = 0;
			m_ClusterOverflowCount = 0;
			SetDebugViewTexture(nullptr);
			return;
		}
		if (countView)
			UpdateClusterStats(packet);
		const int width = packet.viewportW > 0 ? packet.viewportW : 1280;
		const int height = packet.viewportH > 0 ? packet.viewportH : 720;
		auto debugTex = GetTextureByName("debug_view");
		if (!debugTex || debugTex->GetWidth() != width || debugTex->GetHeight() != height)
		{
			debugTex = Texture::Create("debug_view");
			debugTex->CreateEmpty(width, height, 0, TextureFormat::RGBA8, TextureType::TEXTURE_2D);
			m_EntityManager->Add(debugTex);
		}
		const char *shaderName = countView ? "cluster_count_debug_shader" : "cluster_grid_debug_shader";
		const char *shaderPath = countView ? "Resource/Shader/ClusterLightCountDebug.glsl" : "Resource/Shader/ClusterGridDebug.glsl";
		auto shader = GetShaderByName(shaderName);
		if (!shader)
		{
			shader = Shader::Create(shaderName, ShaderType::OTHER);
			if (!shader->LoadAndCompile(FileUtil::GetAbsPath(shaderPath)))
			{
				SetDebugViewTexture(nullptr);
				return;
			}
			m_EntityManager->Add(shader);
		}
		auto depth = GetTextureByName("gbuffer_depth");
		if (!depth)
		{
			SetDebugViewTexture(nullptr);
			return;
		}

		auto *cmd = Cmd();
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->PushRenderTarget();
		auto debugPass = Pass::Create("ClusterDebugViewFBO");
		debugPass->SetBlendMode(BlendMode::REPLACE);
		debugPass->SetClearMode(ClearMode::COLOR);
		debugPass->AddTexture(debugTex, false);
		debugPass->Bind(false);
		auto quad = MeshUtil::GetUnitQuad();
		shader->Bind();
		shader->BindMesh(quad);
		shader->BindTexture("gbuffer_depth", depth);
		shader->BindFloat("u_cluster_viewport", static_cast<float>(width), static_cast<float>(height));
		shader->BindFloat("u_cluster_near_far", packet.camera.nearClip, packet.camera.farClip);
		if (countView)
			cmd->SetStorageBufferNamed("ClusterCountBuffer", 1, m_ClusterCountBuffer);
		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::LESS, false, false, CullMode::NONE);
		cmd->DrawIndexed(static_cast<unsigned int>(quad->Indices.Data.size()));
		shader->UnBind();
		debugPass->UnBind();
		cmd->PopRenderTarget();
		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::LESS, true, true, CullMode::NONE);
		SetDebugViewTexture(debugTex);
	}

	void DeferredPipeline::ResolveClusteredLighting(FramePacket &packet)
	{
		const bool requested = packet.switches.test(static_cast<size_t>(PipelineSwitch::CLUSTERED_LIGHTING));
		const bool debugRequested = packet.switches.test(static_cast<size_t>(PipelineSwitch::CLUSTER_GRID_VIEW))
			|| packet.switches.test(static_cast<size_t>(PipelineSwitch::CLUSTER_LIGHT_COUNT_VIEW));
		int state = 0;
		if (requested || debugRequested)
		{
			state = 2;
			if (GRHIDevice != nullptr && GRHIDevice->GetCapabilities().SupportsClusteredLighting)
			{
				state = 3;
				if (packet.camera.nearClip > 0.0f && packet.camera.farClip > packet.camera.nearClip
					&& EnsureClusterResources(packet))
					state = requested ? 1 : 4;
			}
		}
		int previous = m_ClusteredLightingState.exchange(state);
		if (state == 2 && previous != 2)
			FURYW << "Clustered lighting requested but the active backend lacks the required feature set; using deferred fallback";
		if (state == 3 && previous != 3)
			FURYW << "Clustered lighting shaders or resources are unavailable; using deferred fallback";
		packet.clusteredLighting = state == 1;
		packet.clusterAssignmentValid = state == 1 || state == 4;
		if (packet.clusterAssignmentValid)
			AssignClusters(packet);
	}

	void DeferredPipeline::ExecutePacket(FramePacket &packet)
	{
		FURY_ZONE_NAMED("ExecutePacket");
		ASSERT_MSG(packet.camera.valid, "FramePacket.camera not valid!");
		InstancedMeshStreamer::Get().BeginFrame(packet.frameIndex);

		const auto benchFrameStart = std::chrono::steady_clock::now();

		// pre
		m_CurrentShader = nullptr;
		m_CurrentMateral = nullptr;
		m_CurrentMesh = nullptr;

		m_CacheHits = 0;
		m_CacheRebuilds = 0;

		packet.shadowResults.clear();
		packet.shadowResults.resize(packet.lights.size());
		packet.frameShadowTemps.clear();

		// Per-instance frustum culling + HISM LOD bucketing on packet data
		// (game-thread gather snapshot; runs on the GL thread now).
		if (!packet.instanced.empty())
		{
			FURY_ZONE_NAMED("InstancedCulling");
			for (auto &pk : packet.instanced)
				BuildInstancedBatches(pk, packet.camera.frustum, packet.camera, pk.batches);
		}

		// draw passes

		auto *cmd = Cmd();
		if (cmd == nullptr)
			return;
		// The tracked primitive mode survives DrawDebug's line draws from
		// the previous frame; every draw below is triangles.
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);

		const int storageMode = packet.shadowAtlasMode ? 1 : 0;
		if (m_LastShadowStorageMode != storageMode)
		{
			FURYI << "Shadow storage: " << (packet.shadowAtlasMode ? "atlas" : "per-light");
			m_LastShadowStorageMode = storageMode;
		}
		if (packet.shadowAtlasMode)
		{
			if (EnsureShadowAtlas(packet.shadowAtlasSize))
				DrawShadowAtlas(packet);
			else
			{
				for (unsigned int lightIndex : packet.localLightIndices)
					packet.lights[lightIndex].castShadows = false;
			}
		}
		else if (m_ShadowAtlas)
		{
			m_ShadowAtlas.reset();
			m_ShadowAtlasSize = 0;
		}
		ResolveClusteredLighting(packet);

		unsigned int passCount = static_cast<int>(packet.sortedPasses.size());

		// The chain replaces the LAST quad pass (the screen write)
		// but keeps intermediate quad passes (e.g. pass_combine)
		// running so their outputs stay readable.
		const bool chainReplacesFinal =
			!packet.chain.empty() &&
			(!packet.hdrMode || HasHDRComposite());

		double gbufferMs = 0.0;
		for (unsigned int i = 0; i < passCount; i++)
		{
			auto &pass = packet.sortedPasses[i];
			const auto &passName = pass->GetName();

			FURY_ZONE_DYNAMIC(passName.c_str());
			FURY_GPU_ZONE_DYNAMIC(passName.c_str());

			auto drawMode = pass->GetDrawMode();

			m_CurrentShader = pass->GetFirstShader();

			// Skip only the last quad pass (the screen write);
			// earlier quad passes must still produce their outputs
			// for the chain to read.
			bool isLastQuadPass = (chainReplacesFinal &&
				drawMode == DrawMode::QUAD &&
				i == passCount - 1);
			if (isLastQuadPass)
				continue;
			RenderMetrics::RecordPass();

			// enable gamma correction on last pass (legacy path;
			// the chain encodes itself)
			bool isFinalLegacyPass = !chainReplacesFinal && (i == passCount - 1);
			if (isFinalLegacyPass)
				cmd->SetSRGBWriteEnabled(true);

			if (drawMode == DrawMode::OPAQUE)
			{
				const auto gbufferStart = std::chrono::steady_clock::now();
				pass->Bind();
				m_GeometryClusters->Prepare(packet, pass);
				const size_t opaqueCount = packet.opaqueUnits.size();

				// Veg pre-z (inline pre-phase, not a separate pass):
				// flagged units seed depth depth-only, then shade once
				// at EQUAL. Skipped when nothing flagged is visible.
				bool vegPreZ = packet.switches.test((size_t)PipelineSwitch::VEGETATION_PREZ);
				if (kVegPreZEnv != nullptr)
					vegPreZ = kVegPreZEnv[0] != '0';
				PreZDepthShaders preZShaders;
				if (vegPreZ)
					vegPreZ = AnyPreZVisible(packet);
				if (vegPreZ)
				{
					preZShaders = FetchPreZDepthShaders(this);
					// EQUAL reuse requires every flagged draw's matching depth variant.
					vegPreZ = PreZShadersCoverVisible(packet, preZShaders);
				}
				if (vegPreZ)
				{
					FURY_ZONE_NAMED("VegPreZ");
					cmd->SetColorWriteEnabled(false);
					cmd->SetDepthState(CompareMode::LESS, true, true);
					for (const auto &unit : packet.opaqueUnits)
						DrawUnit(pass, unit, packet, -1, &preZShaders);
					DrawInstancedUnits(pass, packet, PreZFilter::Flagged, &preZShaders);
					cmd->SetColorWriteEnabled(true);
				}

				// Main phase: non-flagged units keep LESS + depth write
				// (they also early-out against the seeded foliage depth).
				for (const auto &unit : packet.opaqueUnits)
				{
					if (vegPreZ && !unit.billboard && unit.material && unit.material->GetPreZ())
						continue;
					DrawUnit(pass, unit, packet);
				}
				DrawInstancedUnits(pass, packet,
					vegPreZ ? PreZFilter::Unflagged : PreZFilter::None, nullptr);
				m_GeometryClusters->Execute(packet, pass);
				for (size_t i = opaqueCount; i < packet.opaqueUnits.size(); ++i)
					DrawUnit(pass, packet.opaqueUnits[i], packet);

				// EQUAL reuse: shade the front-most foliage layer only.
				if (vegPreZ)
				{
					cmd->SetDepthState(CompareMode::EQUAL, true, false);
					for (const auto &unit : packet.opaqueUnits)
					{
						if (unit.billboard || !unit.material || !unit.material->GetPreZ())
							continue;
						DrawUnit(pass, unit, packet);
					}
					DrawInstancedUnits(pass, packet, PreZFilter::Flagged, nullptr);
					cmd->SetDepthState(CompareMode::LESS, true, true);
				}
				gbufferMs = std::chrono::duration<double, std::milli>(
					std::chrono::steady_clock::now() - gbufferStart).count();
			}
			else if (drawMode == DrawMode::TRANSPARENT)
			{
				pass->Bind();

				// Back-to-front (gather-side sort) alpha-blended base:
				// ambient + emissive + albedo*alpha compositing.
				for (const auto &unit : packet.transparentUnits)
					DrawUnit(pass, unit, packet);

				// CPU-driven billboard particles. Drawn after
				// transparent mesh units so they participate in
				// back-to-front sort order. Particles are emissive
				// in v1 (no light sampling) -- they go between the
				// base pass and the additive light pass, NOT into
				// the additive loop (which would double-bright
				// the smoke/fire).
				if (!packet.particles.empty())
				{
					// Picks THE dominant shadow source per emitter (one
					// per particle draw; mesh transparents evaluate every
					// light in the additive loop instead). Highest score
					// wins; dir uses CSM when the switch is on, else
					// dir-single.
					auto pickShadowSourceFor =
						[&](const Vector4 &emitterPos,
							ParticleShadowInfo &info)
					{
						// Score = light arriving at the emitter: raw
						// intensity for the directional (NO distance term --
						// intensity/dist2 reads the sun node's parked
						// position; a near-origin dim sun outscored every
						// local light and the spot path never ran),
						// intensity x linear falloff for point/spot.
						struct Candidate {
							int lightIndex;
							LightType type;
							float score;
						};
						std::vector<Candidate> cands;
#ifdef FURY_BUILD_DEBUG
						std::vector<std::string> rejected;
#endif
						for (int li = 0; li < (int)packet.lights.size(); ++li)
						{
							const auto &pl = packet.lights[li];
							if (!pl.castShadows) { FURY_SHADOW_REJECTF("noCast: %s", pl.name.c_str()); continue; }
							const auto &sr = packet.shadowResults[li];
							if (!sr.texture) { FURY_SHADOW_REJECTF("noShadowTex: %s", pl.name.c_str()); continue; }
							info.anyCaster = true;
							auto wp = pl.worldPos;
							float dx = wp.x - emitterPos.x;
							float dy = wp.y - emitterPos.y;
							float dz = wp.z - emitterPos.z;
							float dist2 = dx * dx + dy * dy + dz * dz;

							// Influence gate: only lights that REACH
							// this emitter may be ranked -- Particle.glsl
							// reads an out-of-range source as fully lit.
							if (pl.type == LightType::POINT)
							{
								float r = pl.effectiveRadius;
								if (dist2 > r * r) { FURY_SHADOW_REJECTF("radius P: %s", pl.name.c_str()); continue; }
							}
							else if (pl.type == LightType::SPOT)
							{
								float r = pl.effectiveRadius;
								if (dist2 > r * r)
								{
									FURY_SHADOW_REJECTF("radius S r=%.2f: %s",
										r, pl.name.c_str());
									continue;
								}
								// Emitter must lie within the outer cone;
								// dx is emitter->light so the inside test
								// flips sign: cosTheta < -cosOuter.
								float dist = std::sqrt(dist2) + 1e-4f;
								const Vector4 &lightFwd = pl.worldDir;
								float cosTheta = (dx * lightFwd.x + dy * lightFwd.y + dz * lightFwd.z) / dist;
								float cosOuter = std::cos(pl.outterAngle * 0.5f);
								if (cosTheta >= -cosOuter)
								{
									FURY_SHADOW_REJECTF(
										"cone S cosT=%.4f cosOuter=%.4f outAngle=%.2f fwd=(%.3f,%.3f,%.3f): %s",
										cosTheta, cosOuter, pl.outterAngle,
										lightFwd.x, lightFwd.y, lightFwd.z,
										pl.name.c_str());
									continue;
								}
							}

							float score;
							if (pl.type == LightType::DIRECTIONAL)
								score = pl.intensity;
							else
								score = pl.intensity
									* std::max(0.0f, 1.0f - std::sqrt(dist2)
										/ pl.effectiveRadius);
							cands.push_back({li, pl.type, score});
						}
						std::sort(cands.begin(), cands.end(),
							[](const Candidate &a, const Candidate &b)
							{ return a.score > b.score; });

						auto populateFrom = [&](int lightIndex, LightType t)
						{
							const auto &pl = packet.lights[lightIndex];
							const auto &sr = packet.shadowResults[lightIndex];
							info.texture = sr.texture;
							info.atlas = packet.shadowAtlasMode && sr.hasShadowTile;
							info.shadowRect = sr.shadowRect.ToUV(packet.shadowAtlasSize);
							// Cached matrices map camera-view -> shadow
							// UV (deferred convention); particles feed
							// world pos, so append the camera's
							// invert-world to chain world->view->shadow UV.
							const Matrix4 &viewFromWorld = packet.camera.invertWorldMatrix;
							if (t == LightType::POINT)
							{
								info.type = 1;
								info.lightPos = Vector4(pl.worldPos.x, pl.worldPos.y, pl.worldPos.z, 0);
								info.lightRadius = pl.effectiveRadius;
							}
							else if (t == LightType::SPOT)
							{
								info.type = 4;
								info.matrix = sr.single * viewFromWorld;
								// Cone-test inputs: Particle.glsl is
								// emissive, so the cone falloff lives in
								// the shadow factor.
								info.lightPos = Vector4(pl.worldPos.x, pl.worldPos.y, pl.worldPos.z, 0);
								info.lightDir = pl.worldDir;
								info.coneHalfInner = pl.innerAngle * 0.5f;
								info.coneHalfOuter = pl.outterAngle * 0.5f;
							}
							else if (t == LightType::DIRECTIONAL)
							{
								if (packet.switches.test((size_t)PipelineSwitch::CASCADED_SHADOW_MAP)
									&& !sr.csm.empty())
								{
									info.type = 3;
									for (int c = 0; c < 4; c++)
										info.csmMatrices[c] = sr.csm[c] * viewFromWorld;
									info.shadowFar = sr.shadowFar;
									info.csmCount = packet.csmSplitCount;
								}
								else
								{
									info.type = 2;
									info.matrix = sr.single * viewFromWorld;
								}
							}
						};

						int pickedIndex = -1;
						LightType pickedType = LightType::POINT;
						if (!cands.empty())
						{
							pickedIndex = cands.front().lightIndex;
							pickedType = cands.front().type;
							populateFrom(pickedIndex, pickedType);
						}

#ifdef FURY_BUILD_DEBUG
						// FURY_SHADOW_DEBUG=1 dumps the pick + rejection
						// reasons (one block per emitter per frame --
						// headless debugging only).
						static const bool kShadowDbg =
							std::getenv("FURY_SHADOW_DEBUG") != nullptr;
						if (kShadowDbg)
						{
							std::fprintf(stderr,
								"[shadowpick] emitter(%.0f,%.0f,%.0f) -> %s type=%d\n",
								emitterPos.x, emitterPos.y, emitterPos.z,
								pickedIndex >= 0 ? packet.lights[pickedIndex].name.c_str() : "(none)",
								info.type);
							if (pickedIndex >= 0 && pickedType == LightType::SPOT)
							{
								const auto &l = packet.lights[pickedIndex];
								std::fprintf(stderr,
									"    spot inner=%.4f outter=%.4f rad (%.1f/%.1f deg)\n",
									l.innerAngle, l.outterAngle,
									l.innerAngle * 57.2958f, l.outterAngle * 57.2958f);
							}
							for (const auto &r : rejected)
								std::fprintf(stderr, "    reject %s\n", r.c_str());
						}
#endif
					};

					for (const auto &pp : packet.particles)
					{
						// Mirror the renderer's blend mode onto the draw
						// state. Particle renderers don't bind the
						// pipeline's Pass blend -- each emitter has
						// its own ALPHA/ADDITIVE choice.
						cmd->SetBlendMode(pp.blendMode == ParticleBlend::ADDITIVE
							? BlendMode::ADD : BlendMode::ALPHA);
						// Depth-tested, NOT depth-written (the
						// transparent pass convention).
						cmd->SetDepthState(pass->GetCompareMode(), true, false);
						// Per-renderer shadow selection -- pick the
						// dominant casting light for THIS emitter.
						ParticleShadowInfo shadowInfo;
						pickShadowSourceFor(pp.worldPos, shadowInfo);
						ParticleRenderer::DrawPacket(pp, packet.camera, &shadowInfo);
						cmd->SetDepthState(pass->GetCompareMode(), true, true);
					}
					cmd->SetBlendMode(pass->GetBlendMode());
				}

				// One additive (ONE, ONE) draw per light so
				// transparents pick up direct lighting without light arrays. The forward shader premultiplies diffuse by alpha and leaves specular full-strength (glass highlights); per-light occlusion between transparents is ignored -- documented approximation.
				if (!packet.lights.empty())
				{
					// Additive over the pass's declared alpha blend: restore exactly when the loop exits so the deviation doesn't leak.
					cmd->SetBlendMode(BlendMode::ADD);
					for (int li = 0; li < (int)packet.lights.size(); ++li)
					{
						for (const auto &unit : packet.transparentUnits)
							DrawUnit(pass, unit, packet, li);
					}
					cmd->SetBlendMode(pass->GetBlendMode());
				}
			}
			else if (drawMode == DrawMode::QUAD)
			{
				// The combine pass owns sky LUT/cloud rendering: it is the
				// first consumer (aerial perspective + cloud composite) and
				// the renders bind their own FBOs, so run before pass bind.
				if (packet.hdrMode && packet.sky.valid && packet.sky.enabled && packet.sky.owner
					&& (pass->GetName() == "pass_combine" || pass->GetName() == "pass_probe_volume"))
				{
					int rtw = 1280, rth = 720;
					if (pass->GetTextureCount(false) > 0 && pass->GetTextureAt(0, false) != nullptr)
					{
						rtw = pass->GetTextureAt(0, false)->GetWidth();
						rth = pass->GetTextureAt(0, false)->GetHeight();
					}
					const bool ambientConsumer = pass->GetName() == "pass_probe_volume"
						&& std::any_of(packet.probeVolumes.begin(), packet.probeVolumes.end(),
							[](const PacketProbeVolume &volume) { return volume.skyOcclusion; });
					packet.sky.owner->EnsureLutsRender(packet.sky.params, packet.camera,
						rtw, rth, GetTextureByName("gbuffer_depth"), packet.frameIndex, ambientConsumer);
				}
				if (pass->GetName() == "pass_probe_volume")
				{
					if (!packet.probeVolumes.empty())
					{
						pass->Bind();
						DrawProbeVolumes(pass, packet);
					}
				}
				else
				{
					pass->Bind();
					DrawQuad(pass, packet);
				}
			}
			else if (drawMode == DrawMode::SKY)
			{
				// DrawSky owns the bind: LUT updates render into their
				// own FBOs first, then pass_sky binds (no clear -- it
				// would wipe hdr_composite).
				DrawSky(pass, packet);
			}
			else if (drawMode == DrawMode::OCEAN)
			{
				// Same owned-bind pattern as DrawSky (needs a pre-pass
				// depth copy for shore foam before the pass binds).
				DrawOcean(pass, packet);
			}
			else if (drawMode == DrawMode::LIGHT)
			{
				pass->Bind(true);

				if (packet.clusteredLighting)
				{
					if (!packet.shadowAtlasMode)
						DrawLocalLightShadows(packet);
					for (int li = 0; li < (int)packet.lights.size(); ++li)
						if (packet.lights[li].type == LightType::DIRECTIONAL)
							DrawDirLight(pass, packet, li);
					DrawClusteredLights(pass, packet);
				}
				else
				{
					for (int li = 0; li < (int)packet.lights.size(); ++li)
					{
						const auto &pl = packet.lights[li];
						if (pl.type == LightType::DIRECTIONAL)
							DrawDirLight(pass, packet, li);
						else if (pl.type == LightType::POINT)
							DrawPointLight(pass, packet, li);
						else
							DrawSpotLight(pass, packet, li);
					}
				}
			}

			pass->UnBind();

			if (isFinalLegacyPass)
				cmd->SetSRGBWriteEnabled(false);

			if (m_CurrentShader != nullptr)
				m_CurrentShader->UnBind();

			m_CurrentShader = nullptr;
			m_CurrentMateral = nullptr;
			m_CurrentMesh = nullptr;
		}

		// Run the postprocess chain if one is active. The chain's
		// final write hits the default framebuffer (or the editor's
		// RenderTarget if set) with sRGB encode baked into the
		// shader's u_gamma_correct uniform (since the FBOs we bind
		// are non-sRGB).
		if (chainReplacesFinal)
			RunPostProcessChain(packet);

		// draw debug
		if ((packet.switches.test((size_t)PipelineSwitch::CUSTOM_BOUNDS) ||
			packet.switches.test((size_t)PipelineSwitch::LIGHT_BOUNDS) ||
			packet.switches.test((size_t)PipelineSwitch::MESH_BOUNDS) ||
			packet.switches.test((size_t)PipelineSwitch::OCTREE_BOUNDS) ||
			packet.switches.test((size_t)PipelineSwitch::EDITOR_GRID)) ||
			!packet.debug.buoyMarks.empty() || !packet.debug.probeOverlays.empty())
		{
			// Bind the final output with its viewport transform for overlays.
			const RHIRenderTargetSetRef debugSet =
				packet.renderTarget != nullptr ? packet.renderTarget->GetTargetSet() : nullptr;
			const bool debugToRT = debugSet != nullptr;
			if (debugToRT)
			{
				cmd->PushRenderTarget();
				cmd->BeginRenderTargets(debugSet, ClearMode::NONE, Color(0, 0, 0, 0));
			}
			else
			{
				cmd->BeginBackbuffer(packet.windowW, packet.windowH, ClearMode::NONE, Color(0, 0, 0, 0));
			}

			DrawDebug(packet);

			if (debugToRT)
				cmd->PopRenderTarget();
		}

		// Buffer debug view (viewport toolbar "View SSAO/SSR"): runs
		// the effect's DEBUG_VIEW variant into the "debug_view"
		// texture; the editor presents it in place of the scene.
		if (packet.switches.test((size_t)PipelineSwitch::CLUSTER_GRID_VIEW))
			DrawClusterDebugView(false, packet);
		else if (packet.switches.test((size_t)PipelineSwitch::CLUSTER_LIGHT_COUNT_VIEW))
			DrawClusterDebugView(true, packet);
		else if (packet.switches.test((size_t)PipelineSwitch::SSAO_VIEW))
			DrawEffectDebugView("SSAO", packet);
		else if (packet.switches.test((size_t)PipelineSwitch::SSR_VIEW))
			DrawEffectDebugView("SSR", packet);
		else
		{
			m_ClusterMaxLightCount = 0;
			m_ClusterOverflowCount = 0;
			SetDebugViewTexture(nullptr);
		}

		// post
		m_CurrentShader = nullptr;
		m_CurrentMateral = nullptr;
		m_CurrentMesh = nullptr;

		// The pool only reuses textures with no remaining borrowers. Frame
		// results and editor previews can retain these beyond this frame.
		for (auto &tex : packet.frameShadowTemps)
			Texture::ReleaseTemporary(tex);
		packet.frameShadowTemps.clear();

		FURY_PLOT("drawcmd_hits", (double)m_CacheHits);
		FURY_PLOT("drawcmd_rebuilds", (double)m_CacheRebuilds);
		FURY_PLOT("draw_calls", (double)RenderUtil::Instance()->GetDrawCall());
		if (kClusterBench)
		{
			const double frameMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - benchFrameStart).count();
			static double frameTotal = 0.0;
			static double gbufferTotal = 0.0;
			static double assignTotal = 0.0;
			static int samples = 0;
			frameTotal += frameMs;
			gbufferTotal += gbufferMs;
			assignTotal += m_LastClusterAssignMs;
			++samples;
			if (packet.frameIndex % 120 == 0)
			{
				UpdateClusterStats(packet);
				FURYI << "Cluster bench frame_cpu_ms=" << frameTotal / samples
					<< " gbuffer_cpu_ms=" << gbufferTotal / samples
					<< " last_frame_cpu_ms=" << frameMs
					<< " assign_ms=" << assignTotal / samples
					<< " draw_calls=" << RenderUtil::Instance()->GetDrawCall()
					<< " local_lights=" << packet.localLightIndices.size()
					<< " max_count=" << m_ClusterMaxLightCount.load()
					<< " overflow=" << m_ClusterOverflowCount.load();
			}
		}
	}

	void DeferredPipeline::ReplayDrawCommand(DrawCommand &cmd, const std::shared_ptr<Pass> &pass,
		const Matrix4 *worldMatrix, FramePacket &packet)
	{
		auto shader = cmd.shader;
		auto material = cmd.material;

		bool materialChanged = material != m_CurrentMateral;
		m_CurrentMateral = material;

		bool shaderChanged = materialChanged || shader != m_CurrentShader;
		m_CurrentShader = shader;

		int cursor = 0;
		if (shaderChanged)
		{
			m_CurrentMesh = nullptr;
			materialChanged = true;

			shader->Bind();
			shader->BindCameraData(packet.camera);

			for (const auto &tb : cmd.passTextureBinds)
				cursor = shader->BindTextureAt(cursor, tb.location, tb.texture);
		}
		if (materialChanged)
		{
			if (!shaderChanged)
				cursor = cmd.passBoundCount;
			for (const auto &tb : cmd.textureBinds)
				cursor = shader->BindTextureAt(cursor, tb.location, tb.texture);
			for (const auto &ub : cmd.uniformBinds)
				ub.uniform->BindAt(ub.location);
			shader->BindFloatLocation(cmd.alphaCutoffLoc, cmd.alphaCutoff);
		}
		shader->SetTextureUnitCursor(cursor);

		// Wind sway uniforms. Bound per draw (u_time advances every
		// frame); silent no-op on shaders without the WIND variant.
		if (cmd.wind)
		{
			shader->BindFloatLocation(cmd.timeLoc, packet.engineTime);
			shader->BindFloatLocation(cmd.windParamsLoc, packet.windParams.x,
				packet.windParams.y, packet.windParams.z, packet.windParams.w);
		}

		if (pass->GetDrawMode() == DrawMode::TRANSPARENT)
			shader->BindIntLocation(cmd.lightTypeLoc, 0);

		if (worldMatrix != nullptr)
			shader->BindMatrixLocation(cmd.worldMatrixLoc, &worldMatrix->Raw[0]);

	}

	void DeferredPipeline::DrawUnitCached(const std::shared_ptr<Pass> &pass, const PacketUnit &unit,
		FramePacket &packet, const PreZDepthShaders *preZShaders)
	{
		auto material = unit.material;
		auto mesh = unit.mesh;
		const int drawSubMesh = unit.subMesh;
		const bool billboard = unit.billboard;

		const std::uint64_t key = unit.nodeKey
			^ (static_cast<std::uint64_t>(drawSubMesh + 1) << 48)
			^ (static_cast<std::uint64_t>(pass->GetRenderIndex() & 0xff) << 40)
			^ (static_cast<std::uint64_t>(unit.lodIndex & 0xff) << 56);
		// Pre-z entries cache separately: same key shape, depth shaders.
		auto &cache = preZShaders ? m_PreZDrawCommandCache : m_DrawCommandCache;
		auto &cmd = cache[key];

		if (cmd.shader == nullptr || cmd.material != material || cmd.mesh != mesh
			|| cmd.materialVersion != material->GetRenderVersion())
		{
			++m_CacheRebuilds;

			const bool wind = material->GetWindEnabled();
			std::shared_ptr<Shader> shader;
			if (preZShaders != nullptr)
			{
				// Depth-only pre-phase: the prez_depth_* variants, same
				// alpha-test/wind inputs as the gbuffer draw so the
				// displacement and linear depth match bit-for-bit.
				const bool alphaTest = material->GetAlphaMode() == AlphaMode::MASK &&
					material->GetTexture(Material::DIFFUSE_TEXTURE) != nullptr;
				shader = preZShaders->Pick(false, alphaTest, wind);
				if (shader == nullptr)
				{
					FURYW << "Failed to draw pre-z unit " << unit.nodeKey << ", shader not found!";
					cmd = DrawCommand();
					return;
				}
			}
			else
			{
				shader = ResolveMeshShader(pass, material, mesh, billboard, false);
				if (shader == nullptr)
				{
					FURYW << "Failed to draw unit " << unit.nodeKey << ", shader not found!";
					cmd = DrawCommand();
					return;
				}
			}

			cmd = DrawCommand();
			cmd.shader = shader;
			cmd.material = material;
			cmd.mesh = mesh;
			cmd.materialVersion = material->GetRenderVersion();
			cmd.subMesh = drawSubMesh;
			cmd.cullOff = material->GetTwoSided() || billboard;
			// Depth variants carry no texture flags -- wind comes from the
			// material so u_time/u_wind_params patch identically to the
			// gbuffer draw (EQUAL reuse depends on it).
			cmd.wind = preZShaders ? wind :
				(shader->GetTextureFlags() & (unsigned int)ShaderTexture::WIND) != 0;
			cmd.alphaCutoff = material->GetAlphaMode() == AlphaMode::MASK ? material->GetAlphaCutoff() : -1.0f;

			CacheMaterialBindings(cmd, billboard);
			for (unsigned int i = 0; i < pass->GetTextureCount(true); i++)
			{
				auto ptr = pass->GetTextureAt(i, true);
				cmd.passTextureBinds.push_back({ shader->GetUniformLocation(ptr->GetName()), ptr });
			}
			for (const auto &tb : cmd.passTextureBinds)
				if (tb.location != -1 && tb.texture != nullptr)
					++cmd.passBoundCount;

			cmd.worldMatrixLoc = shader->GetUniformLocation(Matrix4::WORLD_MATRIX);
			cmd.alphaCutoffLoc = shader->GetUniformLocation("u_alpha_cutoff");
			cmd.timeLoc = shader->GetUniformLocation("u_time");
			cmd.windParamsLoc = shader->GetUniformLocation("u_wind_params");
			cmd.lodDebugLoc = shader->GetUniformLocation("lod_debug_color");
			cmd.lightTypeLoc = shader->GetUniformLocation("u_light_type");
		}
		else
		{
			++m_CacheHits;
		}

		if (cmd.shader->GetDirty()) return;
		ReplayDrawCommand(cmd, pass, &unit.worldMatrix, packet);

#if WITH_DBG_OVERLAY
		// LOD debug tint per unit tier (bound per draw: programs retain
		// stale values otherwise, see the uncached path's note).
		if (packet.switches.test((size_t)PipelineSwitch::LOD_DEBUG_COLORS))
		{
			Color lodColor = GetLodDebugColor(static_cast<unsigned int>(unit.lodIndex));
			cmd.shader->BindFloatLocation(cmd.lodDebugLoc, lodColor.r, lodColor.g, lodColor.b, lodColor.a);
		}
		else
		{
			cmd.shader->BindFloatLocation(cmd.lodDebugLoc, 0.0f, 0.0f, 0.0f, 0.0f);
		}
#endif

		bool meshChanged = mesh != m_CurrentMesh;
		m_CurrentMesh = mesh;
		if (meshChanged)
			cmd.shader->BindMesh(mesh);
		if (mesh->GetDirty()) return;

		auto *rhi = Cmd();
		if (rhi == nullptr)
			return;

		if (mesh->GetSubMeshCount() > 0)
		{
			auto subMesh = mesh->GetSubMeshAt(drawSubMesh);
			if (subMesh == nullptr)
				return;
			cmd.shader->BindSubMesh(mesh, drawSubMesh);
			if (subMesh->GetDirty() || subMesh->Indices.GetDirty()
				|| subMesh->Indices.GetRHIBuffer() == nullptr) return;
			if (cmd.cullOff) rhi->SetCullMode(CullMode::NONE);
			rhi->DrawIndexed(static_cast<unsigned int>(subMesh->GetIndexCount()), subMesh->GetFirstIndex());

			RenderUtil::Instance()->IncreaseTriangleCount(static_cast<unsigned int>(subMesh->GetIndexCount()));
		}
		else
		{
			if (mesh->Indices.GetDirty() || mesh->Indices.GetRHIBuffer() == nullptr) return;
			if (cmd.cullOff) rhi->SetCullMode(CullMode::NONE);
			rhi->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));

			RenderUtil::Instance()->IncreaseTriangleCount(static_cast<unsigned int>(mesh->GetIndexCount()));
		}

		if (cmd.cullOff)
		{
			if (pass->GetCullMode() != CullMode::NONE)
				rhi->SetCullMode(pass->GetCullMode());
		}

		RenderUtil::Instance()->IncreaseMeshCount();
		RenderUtil::Instance()->IncreaseDrawCall();
	}

	void DeferredPipeline::DrawUnit(const std::shared_ptr<Pass> &pass, const PacketUnit &unit,
		FramePacket &packet, int lightIndex, const PreZDepthShaders *preZShaders)
	{
		auto material = unit.material;
		auto mesh = unit.mesh;
		if (!mesh || !material)
			return;

		auto *cmd = Cmd();
		if (cmd == nullptr)
			return;

		// Depth-only pre-phase entry: flagged non-billboard units only,
		// drawn with the depth shader variants (callers gate the pass
		// on the same predicate, this just skips stragglers).
		if (preZShaders != nullptr)
		{
			if (!material->GetPreZ() || unit.billboard)
				return;
			if (!mesh->IsSkinnedMesh())
			{
				DrawUnitCached(pass, unit, packet, preZShaders);
				return;
			}
			DrawUnitPreZ(pass, unit, packet, *preZShaders);
			return;
		}

		// Static opaque / transparent-base draws go through the
		// draw-command cache; skinned units and per-light additive
		// draws stay on the dynamic path below.
		const bool cacheable = kDrawCmdCache &&
			(pass->GetDrawMode() == DrawMode::OPAQUE ||
				(pass->GetDrawMode() == DrawMode::TRANSPARENT && lightIndex < 0)) &&
			!mesh->IsSkinnedMesh();
		if (cacheable)
		{
			DrawUnitCached(pass, unit, packet);
			return;
		}

		const int drawSubMesh = unit.subMesh;
		const bool billboard = unit.billboard;

		auto shader = ResolveMeshShader(pass, material, mesh, billboard,
			lightIndex >= 0 && packet.lights[lightIndex].castShadows);

		if (shader == nullptr)
		{
			FURYW << "Failed to draw unit " << unit.nodeKey << ", shader not found!";
			return;
		}
		if (shader->GetDirty()) return;

		bool materialChanged = material != m_CurrentMateral;
		m_CurrentMateral = material;

		bool meshChanged = mesh != m_CurrentMesh;
		m_CurrentMesh = mesh;

		bool shaderChanged = materialChanged || shader != m_CurrentShader;
		m_CurrentShader = shader;

		if (shaderChanged)
		{
			materialChanged = meshChanged = true;

			shader->Bind();
			shader->BindCameraData(packet.camera);

			for (unsigned int i = 0; i < pass->GetTextureCount(true); i++)
			{
				auto ptr = pass->GetTextureAt(i, true);
				shader->BindTexture(ptr->GetName(), ptr);
			}
		}

		if (materialChanged)
		{
			shader->BindMaterial(material);
			if (billboard)
				BindBillboardDefaults(shader, material);

			// Alpha test: only MASK materials get a cutoff >= 0;
			// everything else disables the discard branch via -1.
			// (Programs retain stale uniforms, so bind every time the
			// material changes.)
			shader->BindFloat("u_alpha_cutoff",
				material->GetAlphaMode() == AlphaMode::MASK ? material->GetAlphaCutoff() : -1.0f);
		}

		// Wind sway uniforms. Bound per draw (u_time advances every
		// frame); silent no-op on shaders without the WIND variant.
		if (shader->GetTextureFlags() & (unsigned int)ShaderTexture::WIND)
		{
			shader->BindFloat("u_time", packet.engineTime);
			shader->BindFloat("u_wind_params", packet.windParams.x, packet.windParams.y,
				packet.windParams.z, packet.windParams.w);
		}

		// Forward transparent shading: u_light_type 0 = ambient/emissive
		// base, 1/2/3 = directional/point/spot additive contribution.
		if (pass->GetDrawMode() == DrawMode::TRANSPARENT)
		{
			int lightType = 0;
			if (lightIndex >= 0)
			{
				const auto &pl = packet.lights[lightIndex];
				lightType = (int)pl.type + 1;
				shader->BindLightData(pl);

				// Shadow-receive for this light's direct
				// contribution (matches the deferred path's
				// behavior for opaques). Only the *_shadow_shader
				// variants declare the samplers; on any other
				// shader this block must not even bind dummies.
				if (shader->GetTextureFlags() & (unsigned int)ShaderTexture::SHADOW)
				{
					int shadowType = 0;
					Texture::Ptr shadowTex2D, shadowCube, shadowTexCSM, shadowAtlas;
					Vector4 shadowRect;
					int shadowAtlasEnabled = 0;
					if (pl.castShadows)
					{
						const auto &sr = packet.shadowResults[lightIndex];
						if (sr.texture)
						{
							if (pl.type == LightType::POINT)
							{
								shadowType = 1;
								if (packet.shadowAtlasMode && sr.hasShadowTile)
								{
									shadowAtlas = sr.texture;
									shadowAtlasEnabled = 1;
									shadowRect = sr.shadowRect.ToUV(packet.shadowAtlasSize);
								}
								else
									shadowCube = sr.texture;
								shader->BindMatrix("shadow_matrix", &packet.camera.worldMatrix.Raw[0]);
							}
							else if (pl.type == LightType::DIRECTIONAL &&
								!packet.switches.test((size_t)PipelineSwitch::CASCADED_SHADOW_MAP))
							{
								shadowType = 2;
								shadowTex2D = sr.texture;
								shader->BindMatrix("shadow_matrix", &sr.single.Raw[0]);
							}
							else if (pl.type == LightType::DIRECTIONAL)
							{
								// CSM (CASCADED_SHADOW_MAP on)
								if (!sr.csm.empty())
								{
									shadowType = 3;
									shadowTexCSM = sr.texture;
									shader->BindMatrices("shadow_matrix_csm", (int)sr.csm.size(), &sr.csm[0]);
									shader->BindFloat("shadow_far",
										sr.shadowFar.x, sr.shadowFar.y,
										sr.shadowFar.z, sr.shadowFar.w);
									shader->BindInt("u_csm_count", packet.csmSplitCount);
								}
							}
							else if (pl.type == LightType::SPOT)
							{
								shadowType = 4;
								if (packet.shadowAtlasMode && sr.hasShadowTile)
								{
									shadowAtlas = sr.texture;
									shadowAtlasEnabled = 1;
									shadowRect = sr.shadowRect.ToUV(packet.shadowAtlasSize);
								}
								else
									shadowTex2D = sr.texture;
								shader->BindMatrix("shadow_matrix", &sr.single.Raw[0]);
							}
						}
					}
					shader->BindTexture("shadow_map", shadowTex2D ? shadowTex2D : GetDummyTexture2D());
					shader->BindTexture("shadow_atlas", shadowAtlas ? shadowAtlas : GetDummyTexture2D());
					shader->BindTexture("shadow_buffer", shadowCube ? shadowCube : GetDummyCubeTexture());
					shader->BindTexture("shadow_buffer_csm", shadowTexCSM ? shadowTexCSM : GetDummyTexture2DArray());
					shader->BindFloat("shadow_rect", shadowRect.x, shadowRect.y, shadowRect.z, shadowRect.w);
					shader->BindInt("u_shadow_atlas_enabled", shadowAtlasEnabled);
					shader->BindInt("u_shadow_type", shadowType);
				}
			}
			shader->BindInt("u_light_type", lightType);
		}

		// glTF-standard skinning: skinned vertices reach world space via
		// Final = J_i W * ibm (Joint::GetFinalMatrix), so the mesh node's
		// own world transform must NOT be applied on top -- bind identity.
		const bool skinned = mesh->IsSkinnedMesh();
		if (skinned)
			shader->BindMatrix(Matrix4::WORLD_MATRIX, Matrix4());
		else
			shader->BindMatrix(Matrix4::WORLD_MATRIX, unit.worldMatrix);

		if (meshChanged)
		{
			if (skinned)
				shader->BindMesh(mesh, unit.skinPalette.data(),
					static_cast<int>(unit.skinPalette.size()));
			else
				shader->BindMesh(mesh);
		}
		if (mesh->GetDirty()) return;

		// Per-instance LOD debug tint. When the LOD_DEBUG_COLORS switch is
		// on, push the active LOD's deterministic color onto the shader so
		// the fragment can replace/tint its output. When the switch is off,
		// we still bind the uniform -- but to vec4(0) -- because OpenGL
		// program objects retain their last-set uniform values indefinitely,
		// so a "do nothing" here would leave the previous frame's green
		// baked in. The shader's `lod_debug_color.a > 0.0` gate treats
		// alpha = 0 as "no override" and passes the diffuse through.
		// WITH_DBG_OVERLAY: headless builds included; stripped in Shipping.
#if WITH_DBG_OVERLAY
		if (packet.switches.test((size_t)PipelineSwitch::LOD_DEBUG_COLORS))
		{
			Color lodColor = GetLodDebugColor(static_cast<unsigned int>(unit.lodIndex));
			shader->BindFloat("lod_debug_color", lodColor.r, lodColor.g, lodColor.b, lodColor.a);
		}
		else
		{
			shader->BindFloat("lod_debug_color", 0.0f, 0.0f, 0.0f, 0.0f);
		}
#endif

		// Two-sided materials (foliage) disable backface culling for this
		// unit only; restored right after the draw so the pass's cull
		// mode still governs the next unit.
		const bool cullOff = material->GetTwoSided() || billboard;

		if (mesh->GetSubMeshCount() > 0)
		{
			auto subMesh = mesh->GetSubMeshAt(drawSubMesh);
			if (subMesh == nullptr)
				return;
			shader->BindSubMesh(mesh, drawSubMesh);
			if (subMesh->GetDirty() || subMesh->Indices.GetDirty()
				|| subMesh->Indices.GetRHIBuffer() == nullptr) return;
			if (cullOff) cmd->SetCullMode(CullMode::NONE);
			cmd->DrawIndexed(static_cast<unsigned int>(subMesh->GetIndexCount()), subMesh->GetFirstIndex());

			RenderUtil::Instance()->IncreaseTriangleCount(static_cast<unsigned int>(subMesh->GetIndexCount()));
		}
		else
		{
			if (mesh->Indices.GetDirty() || mesh->Indices.GetRHIBuffer() == nullptr) return;
			if (cullOff) cmd->SetCullMode(CullMode::NONE);
			cmd->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));

			RenderUtil::Instance()->IncreaseTriangleCount(static_cast<unsigned int>(mesh->GetIndexCount()));
		}

		if (cullOff)
		{
			if (pass->GetCullMode() != CullMode::NONE)
				cmd->SetCullMode(pass->GetCullMode());
		}

		if (skinned)
			RenderUtil::Instance()->IncreaseSkinnedMeshCount();
		else
			RenderUtil::Instance()->IncreaseMeshCount();

		RenderUtil::Instance()->IncreaseDrawCall();
	}

	void DeferredPipeline::DrawUnitPreZ(const std::shared_ptr<Pass> &pass, const PacketUnit &unit,
		FramePacket &packet, const PreZDepthShaders &shaders)
	{
		auto material = unit.material;
		auto mesh = unit.mesh;
		const bool skinned = mesh->IsSkinnedMesh();
		const bool alphaTest = material->GetAlphaMode() == AlphaMode::MASK &&
			material->GetTexture(Material::DIFFUSE_TEXTURE) != nullptr;
		const bool wind = material->GetWindEnabled();

		auto shader = shaders.Pick(skinned, alphaTest, wind);
		if (shader == nullptr || shader->GetDirty()) return;

		auto *cmd = Cmd();
		if (cmd == nullptr)
			return;

		shader->Bind();
		shader->BindCameraData(packet.camera);
		// Same material bindings as the gbuffer draw: the depth discard
		// (diffuse alpha x transparency vs cutoff) must match exactly.
		shader->BindMaterial(material);
		shader->BindFloat("u_alpha_cutoff", alphaTest ? material->GetAlphaCutoff() : -1.0f);
		if (wind)
		{
			shader->BindFloat("u_time", packet.engineTime);
			shader->BindFloat("u_wind_params", packet.windParams.x, packet.windParams.y,
				packet.windParams.z, packet.windParams.w);
		}
		shader->BindMatrix(Matrix4::WORLD_MATRIX, skinned ? Matrix4() : unit.worldMatrix);
		if (skinned)
			shader->BindMesh(mesh, unit.skinPalette.data(), static_cast<int>(unit.skinPalette.size()));
		else
			shader->BindMesh(mesh);
		if (mesh->GetDirty() || mesh->Indices.GetDirty() || mesh->Indices.GetRHIBuffer() == nullptr) return;

		const bool cullOff = material->GetTwoSided();
		if (cullOff)
			cmd->SetCullMode(CullMode::NONE);

		cmd->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));
		RenderUtil::Instance()->IncreaseTriangleCount(static_cast<unsigned int>(mesh->GetIndexCount()));

		if (cullOff && pass->GetCullMode() != CullMode::NONE)
			cmd->SetCullMode(pass->GetCullMode());

		if (skinned)
			RenderUtil::Instance()->IncreaseSkinnedMeshCount();
		else
			RenderUtil::Instance()->IncreaseMeshCount();
		RenderUtil::Instance()->IncreaseDrawCall();
	}

	void DeferredPipeline::DrawInstancedUnits(const std::shared_ptr<Pass> &pass, FramePacket &packet,
		PreZFilter filter, const PreZDepthShaders *preZShaders)
	{
		if (packet.instanced.empty())
			return;

		auto *rhi = Cmd();
		if (rhi == nullptr)
			return;

		const bool useSSBO = InstancedMeshStreamer::Get().UseSSBO();
		auto &streamer = InstancedMeshStreamer::Get();

		for (auto &pk : packet.instanced)
		{
			auto baseMesh = pk.mesh;
			if (baseMesh == nullptr)
				continue;

			for (const auto &batch : pk.batches)
			{
				auto tierMesh = baseMesh->GetLodMesh(batch.LodTier);
				if (tierMesh == nullptr || batch.WorldMatrices.empty())
					continue;

				const unsigned int subCount = tierMesh->GetSubMeshCount();
				const unsigned int drawSlots = subCount > 0 ? subCount : 1;
				for (unsigned int sm = 0; sm < drawSlots; ++sm)
				{
					auto material = subCount > 0
						? (sm < pk.materials.size() ? pk.materials[sm] : nullptr)
						: (pk.materials.empty() ? nullptr : pk.materials[0]);
					// Billboard bucket: the quad's material comes from the
					// mesh (the component's slots key to LOD 0's submeshes).
					if (batch.Billboard)
						if (auto bbMat = baseMesh->GetBillboardMaterial())
							material = bbMat;
					if (material == nullptr)
						continue;

					// Pre-z phase split: flagged materials skip the main
					// phase (they come back at EQUAL); billboard tiers never
					// participate (single quads, negligible overdraw).
					if (filter != PreZFilter::None)
					{
						const bool flagged = !batch.Billboard && material->GetPreZ();
						if ((filter == PreZFilter::Flagged) != flagged)
							continue;
					}

					// Cache-off escape hatch: straight to the uncached path.
					if (!kDrawCmdCache)
					{
						const bool wind = material->GetWindEnabled();
						std::shared_ptr<Shader> shader;
						if (preZShaders != nullptr)
						{
							const bool alphaTest = material->GetAlphaMode() == AlphaMode::MASK &&
								material->GetTexture(Material::DIFFUSE_TEXTURE) != nullptr;
							shader = preZShaders->PickInstanced(alphaTest, wind);
						}
						else
						{
							shader = ResolveMeshShader(pass, material, tierMesh, batch.Billboard, false, true);
						}
						if (shader == nullptr)
							continue;
						shader->Bind();
						shader->BindCameraData(packet.camera);
						shader->BindMaterial(material);
						if (batch.Billboard)
							BindBillboardDefaults(shader, material);
						shader->BindFloat("u_alpha_cutoff",
							material->GetAlphaMode() == AlphaMode::MASK ? material->GetAlphaCutoff() : -1.0f);
						const bool windActive = preZShaders != nullptr ? wind :
							(shader->GetTextureFlags() & (unsigned int)ShaderTexture::WIND) != 0;
						if (windActive)
						{
							shader->BindFloat("u_time", packet.engineTime);
							shader->BindFloat("u_wind_params", packet.windParams.x, packet.windParams.y,
								packet.windParams.z, packet.windParams.w);
						}
						const bool cullOff2 = material->GetTwoSided() || batch.Billboard;
						if (cullOff2)
							rhi->SetCullMode(CullMode::NONE);
						streamer.DrawInstanced(shader, tierMesh, subCount > 0 ? (int)sm : -1, batch.WorldMatrices);
						if (cullOff2 && pass->GetCullMode() != CullMode::NONE)
							rhi->SetCullMode(pass->GetCullMode());
						continue;
					}

					// Draw-command cache per (component, tier, submesh).
					const std::uint64_t key = pk.nodeKey
						^ (static_cast<std::uint64_t>(batch.LodTier & 0xff) << 24)
						^ (static_cast<std::uint64_t>(sm + 1) << 40)
						^ (static_cast<std::uint64_t>(pass->GetRenderIndex() & 0xff) << 48)
						^ (useSSBO ? (1ull << 56) : 0);
					// Pre-z entries cache separately: same key, depth shaders.
					auto &cache = preZShaders ? m_PreZDrawCommandCache : m_DrawCommandCache;
					auto &cmd = cache[key];

					if (cmd.shader == nullptr || cmd.material != material || cmd.mesh != tierMesh
						|| cmd.materialVersion != material->GetRenderVersion())
					{
						++m_CacheRebuilds;

						const bool windMat = material->GetWindEnabled();
						std::shared_ptr<Shader> shader;
						if (preZShaders != nullptr)
						{
							const bool alphaTest = material->GetAlphaMode() == AlphaMode::MASK &&
								material->GetTexture(Material::DIFFUSE_TEXTURE) != nullptr;
							shader = preZShaders->PickInstanced(alphaTest, windMat);
							if (shader == nullptr)
							{
								FURYW << "Failed to draw instanced pre-z " << pk.nodeKey << ", shader not found!";
								cmd = DrawCommand();
								continue;
							}
						}
						else
						{
							shader = ResolveMeshShader(pass, material, tierMesh, batch.Billboard, false, true);
							if (shader == nullptr)
							{
								FURYW << "Failed to draw instanced " << pk.nodeKey << ", shader not found!";
								cmd = DrawCommand();
								continue;
							}
						}

						cmd = DrawCommand();
						cmd.shader = shader;
						cmd.material = material;
						cmd.mesh = tierMesh;
						cmd.materialVersion = material->GetRenderVersion();
						cmd.subMesh = subCount > 0 ? (int)sm : -1;
						cmd.cullOff = material->GetTwoSided() || batch.Billboard;
						// Depth variants carry no texture flags -- wind comes
						// from the material so the patch matches the gbuffer.
						cmd.wind = preZShaders != nullptr ? windMat :
							(shader->GetTextureFlags() & (unsigned int)ShaderTexture::WIND) != 0;
						cmd.alphaCutoff = material->GetAlphaMode() == AlphaMode::MASK ? material->GetAlphaCutoff() : -1.0f;

						CacheMaterialBindings(cmd, batch.Billboard);
						for (unsigned int i = 0; i < pass->GetTextureCount(true); i++)
						{
							auto ptr = pass->GetTextureAt(i, true);
							cmd.passTextureBinds.push_back({ shader->GetUniformLocation(ptr->GetName()), ptr });
						}
						for (const auto &tb : cmd.passTextureBinds)
							if (tb.location != -1 && tb.texture != nullptr)
								++cmd.passBoundCount;

						cmd.alphaCutoffLoc = shader->GetUniformLocation("u_alpha_cutoff");
						cmd.timeLoc = shader->GetUniformLocation("u_time");
						cmd.windParamsLoc = shader->GetUniformLocation("u_wind_params");
						cmd.lodDebugLoc = shader->GetUniformLocation("lod_debug_color");
					}
					else
					{
						++m_CacheHits;
					}

					ReplayDrawCommand(cmd, pass, nullptr, packet);

#if WITH_DBG_OVERLAY
					// LOD debug tint per tier (billboard tier gets its own
					// palette slot via its tier index).
					if (packet.switches.test((size_t)PipelineSwitch::LOD_DEBUG_COLORS))
					{
						Color lodColor = GetLodDebugColor(batch.LodTier);
						cmd.shader->BindFloatLocation(cmd.lodDebugLoc, lodColor.r, lodColor.g, lodColor.b, lodColor.a);
					}
					else
					{
						cmd.shader->BindFloatLocation(cmd.lodDebugLoc, 0.0f, 0.0f, 0.0f, 0.0f);
					}
#endif

					if (cmd.cullOff)
						rhi->SetCullMode(CullMode::NONE);

					streamer.DrawInstanced(cmd.shader, tierMesh, subCount > 0 ? (int)sm : -1, batch.WorldMatrices);

					if (cmd.cullOff && pass->GetCullMode() != CullMode::NONE)
						rhi->SetCullMode(pass->GetCullMode());
				}
			}
		}
	}

	void DeferredPipeline::DrawPointLight(const std::shared_ptr<Pass> &pass, FramePacket &packet, int lightIndex)
	{
		FURY_ZONE;
		const auto &pl = packet.lights[lightIndex];
		auto mesh = pl.volumeMesh;
		auto worldMatrix = pl.worldMatrix;

		Shader::Ptr shader = nullptr;
		bool castShadows = pl.castShadows && (!packet.shadowAtlasMode || pl.hasShadowTile);

		// find correct shader.
		shader = GetShaderByName(castShadows
			? (packet.shadowAtlasMode ? "pointlight_atlas_shader" : "pointlight_shadow_shader")
			: "pointlight_shader");
		if (shader == nullptr)
		{
			FURYW << "Shader for light " << pl.name << " not found!";
			return;
		}
		if (shader->GetDirty()) return;
		if (mesh == nullptr) return;
		if (mesh->GetDirty()) mesh->UpdateBuffer();
		if (mesh->GetDirty() || mesh->Indices.GetDirty() || mesh->Indices.GetRHIBuffer() == nullptr) return;

		// draw shadowMap if we castShadows.
		std::pair<Texture::Ptr, Matrix4> shadowData;
		if (castShadows && !packet.shadowAtlasMode)
			shadowData = DrawPointLightShadowMap(packet, lightIndex);

		// ready to draw light volumn
		pass->Bind(false);

		auto *cmd = Cmd();
		if (cmd == nullptr)
			return;

		// change depthTest && face culling state.
		{
			float camNear = (packet.camera.frustum.GetCurrentCorners()[0] - packet.camera.worldPos).Length();
			if (SphereBounds(pl.worldPos, pl.effectiveRadius + camNear).IsInsideFast(packet.camera.worldPos))
			{
				cmd->SetDepthState(pass->GetCompareMode(), false, pass->GetDepthWrite());
				cmd->SetCullMode(CullMode::FRONT);
			}
			else
			{
				cmd->SetDepthState(pass->GetCompareMode(), true, pass->GetDepthWrite());
				cmd->SetCullMode(CullMode::BACK);
			}

			worldMatrix.AppendScale(Vector4(pl.radius, 0.0f));
		}

		shader->Bind();

		shader->BindCameraData(packet.camera);
		shader->BindMatrix(Matrix4::WORLD_MATRIX, worldMatrix);

		if (castShadows && packet.shadowAtlasMode)
		{
			const auto &result = packet.shadowResults[lightIndex];
			shader->BindTexture("shadow_atlas", result.texture ? result.texture : GetDummyTexture2D());
			const Vector4 rect = pl.shadowRect.ToUV(packet.shadowAtlasSize);
			shader->BindFloat("shadow_rect", rect.x, rect.y, rect.z, rect.w);
			shader->BindMatrix("shadow_matrix", &result.single.Raw[0]);
		}
		else if (castShadows && shadowData.first != nullptr)
		{
			shader->BindTexture("shadow_buffer", shadowData.first);
			shader->BindMatrix("shadow_matrix", &shadowData.second.Raw[0]);
		}

		shader->BindLightData(pl);
		shader->BindMesh(mesh);

		for (unsigned int i = 0; i < pass->GetTextureCount(true); i++)
		{
			auto ptr = pass->GetTextureAt(i, true);
			shader->BindTexture(ptr->GetName(), ptr);
		}

		cmd->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));


		shader->UnBind();

		RenderUtil::Instance()->IncreaseDrawCall();
		RenderUtil::Instance()->IncreaseLightCount();

		pass->UnBind();

		// collect used shadow buffer (released at end of ExecutePacket --
		// the transparent pass samples it for shadow-receiving)
		if (castShadows && !packet.shadowAtlasMode)
		{
			packet.frameShadowTemps.push_back(shadowData.first);
			packet.shadowResults[lightIndex].texture = shadowData.first;
			packet.shadowResults[lightIndex].single = shadowData.second;
		}
	}

	void DeferredPipeline::DrawDirLight(const std::shared_ptr<Pass> &pass, FramePacket &packet, int lightIndex)
	{
		FURY_ZONE;
		const auto &pl = packet.lights[lightIndex];
		auto mesh = pl.volumeMesh;
		auto worldMatrix = pl.worldMatrix;

		Shader::Ptr shader = nullptr;
		bool castShadows = pl.castShadows;
		bool useCascaded = packet.switches.test((size_t)PipelineSwitch::CASCADED_SHADOW_MAP);

		// find correct shader.
		shader = GetShaderByName(castShadows ?
			(useCascaded ? "dirlight_csm_shader" : "dirlight_shadow_shader") : "dirlight_shader");
		if (shader == nullptr)
		{
			FURYW << "Shader for light " << pl.name << " not found!";
			return;
		}
		if (shader->GetDirty()) return;
		if (mesh == nullptr) return;
		if (mesh->GetDirty()) mesh->UpdateBuffer();
		if (mesh->GetDirty() || mesh->Indices.GetDirty() || mesh->Indices.GetRHIBuffer() == nullptr) return;

		// draw shadowMap if we castShadows.
		std::pair<Texture::Ptr, std::vector<Matrix4>> cascadedShadowData;
		std::pair<Texture::Ptr, Matrix4> shadowData;
		if (castShadows)
		{
			if (useCascaded)
				cascadedShadowData = DrawCascadedShadowMap(packet, lightIndex);
			else
				shadowData = DrawDirLightShadowMap(packet, lightIndex);
		}

		// ready to draw light volumn
		pass->Bind(false);

		auto *cmd = Cmd();
		if (cmd == nullptr)
			return;

		// change depthTest && face culling state.
		cmd->SetDepthState(pass->GetCompareMode(), true, pass->GetDepthWrite());
		cmd->SetCullMode(CullMode::BACK);

		shader->Bind();

		shader->BindCameraData(packet.camera);
		shader->BindMatrix(Matrix4::WORLD_MATRIX, worldMatrix);

		if (castShadows)
		{
			if (useCascaded && cascadedShadowData.first != nullptr)
			{
				shader->BindTexture("shadow_buffer", cascadedShadowData.first);
				// for cacasded shadow maps
				shader->BindMatrices("shadow_matrix", static_cast<int>(cascadedShadowData.second.size()), &cascadedShadowData.second[0]);
				// split distances from the same source the map render used
				shader->BindFloat("shadow_far", packet.csmSplits[0], packet.csmSplits[1],
					packet.csmSplits[2], packet.csmSplits[3]);
				shader->BindInt("u_csm_count", packet.csmSplitCount);
				shader->BindInt("u_csm_debug", packet.switches.test((size_t)PipelineSwitch::CSM_DEBUG_COLORS) ? 1 : 0);
			}
			else if (shadowData.first != nullptr)
			{
				shader->BindTexture("shadow_buffer", shadowData.first);
				shader->BindMatrix("shadow_matrix", &shadowData.second.Raw[0]);
			}
		}

		shader->BindLightData(pl);
		shader->BindMesh(mesh);

		for (unsigned int i = 0; i < pass->GetTextureCount(true); i++)
		{
			auto ptr = pass->GetTextureAt(i, true);
			shader->BindTexture(ptr->GetName(), ptr);
		}

		cmd->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));


		shader->UnBind();

		RenderUtil::Instance()->IncreaseDrawCall();
		RenderUtil::Instance()->IncreaseLightCount();

		pass->UnBind();

		// collect used shadow buffer (released at end of ExecutePacket);
		// cache the matrix data for the transparent pass's
		// shadow-receive path. CSM stores four matrix slots with the
		// active cascade count and the gathered split distances.
		if (castShadows)
		{
			auto &sr = packet.shadowResults[lightIndex];
			if (useCascaded && cascadedShadowData.first != nullptr)
			{
				packet.frameShadowTemps.push_back(cascadedShadowData.first);
				sr.texture = cascadedShadowData.first;
				sr.csm = cascadedShadowData.second;
				sr.shadowFar = Vector4(-packet.csmSplits[0], -packet.csmSplits[1],
					-packet.csmSplits[2], -packet.csmSplits[3]);
			}
			else if (shadowData.first != nullptr)
			{
				packet.frameShadowTemps.push_back(shadowData.first);
				sr.texture = shadowData.first;
				sr.single = shadowData.second;
			}
		}
	}

	void DeferredPipeline::DrawSpotLight(const std::shared_ptr<Pass> &pass, FramePacket &packet, int lightIndex)
	{
		FURY_ZONE;
		const auto &pl = packet.lights[lightIndex];
		auto mesh = pl.volumeMesh;
		auto worldMatrix = pl.worldMatrix;

		Shader::Ptr shader = nullptr;
		bool castShadows = pl.castShadows && (!packet.shadowAtlasMode || pl.hasShadowTile);

		// find correct shader.
		shader = GetShaderByName(castShadows
			? (packet.shadowAtlasMode ? "spotlight_atlas_shader" : "spotlight_shadow_shader")
			: "spotlight_shader");
		if (shader == nullptr)
		{
			FURYW << "Shader for light " << pl.name << " not found!";
			return;
		}
		if (shader->GetDirty()) return;
		if (mesh == nullptr) return;
		if (mesh->GetDirty()) mesh->UpdateBuffer();
		if (mesh->GetDirty() || mesh->Indices.GetDirty() || mesh->Indices.GetRHIBuffer() == nullptr) return;

		// draw shadowMap if we castShadows.
		std::pair<Texture::Ptr, Matrix4> shadowData;
		if (castShadows && !packet.shadowAtlasMode)
			shadowData = DrawSpotLightShadowMap(packet, lightIndex);

		// ready to draw light volumn
		pass->Bind(false);

		auto *cmd = Cmd();
		if (cmd == nullptr)
			return;

		// change depthTest && face culling state.
		{
			auto coneCenter = pl.worldPos;
			auto coneDir = pl.worldDir;

			float camNear = (packet.camera.frustum.GetCurrentCorners()[0] - packet.camera.worldPos).Length();
			float theta = pl.outterAngle * 0.5f;
			float height = pl.effectiveRadius;
			float extra = camNear / std::sin(theta);

			coneCenter = coneCenter - coneDir * extra;
			height += camNear + extra;

			if (MathUtil::PointInCone(coneCenter, coneDir, height, theta, packet.camera.worldPos))
			{
				cmd->SetDepthState(pass->GetCompareMode(), false, pass->GetDepthWrite());
				cmd->SetCullMode(CullMode::FRONT);
			}
			else
			{
				cmd->SetDepthState(pass->GetCompareMode(), true, pass->GetDepthWrite());
				cmd->SetCullMode(CullMode::BACK);
			}
		}

		shader->Bind();

		shader->BindCameraData(packet.camera);
		shader->BindMatrix(Matrix4::WORLD_MATRIX, worldMatrix);

		if (castShadows && packet.shadowAtlasMode)
		{
			const auto &result = packet.shadowResults[lightIndex];
			shader->BindTexture("shadow_atlas", result.texture ? result.texture : GetDummyTexture2D());
			const Vector4 rect = pl.shadowRect.ToUV(packet.shadowAtlasSize);
			shader->BindFloat("shadow_rect", rect.x, rect.y, rect.z, rect.w);
			shader->BindMatrix("shadow_matrix", &result.single.Raw[0]);
		}
		else if (castShadows && shadowData.first != nullptr)
		{
			shader->BindTexture("shadow_buffer", shadowData.first);
			shader->BindMatrix("shadow_matrix", &shadowData.second.Raw[0]);
		}

		shader->BindLightData(pl);
		shader->BindMesh(mesh);

		for (unsigned int i = 0; i < pass->GetTextureCount(true); i++)
		{
			auto ptr = pass->GetTextureAt(i, true);
			shader->BindTexture(ptr->GetName(), ptr);
		}

		cmd->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));


		shader->UnBind();

		RenderUtil::Instance()->IncreaseDrawCall();
		RenderUtil::Instance()->IncreaseLightCount();

		pass->UnBind();

		// collect used shadow buffer (released at end of ExecutePacket);
		// cache the spot view->shadow UV matrix for the transparent
		// pass + particle block.
		if (castShadows && !packet.shadowAtlasMode && shadowData.first != nullptr)
		{
			packet.frameShadowTemps.push_back(shadowData.first);
			auto &sr = packet.shadowResults[lightIndex];
			sr.texture = shadowData.first;
			sr.single = shadowData.second;
		}
	}

	void DeferredPipeline::DrawProbeVolumes(const std::shared_ptr<Pass> &pass, FramePacket &packet)
	{
		const auto probeStart = std::chrono::steady_clock::now();
		m_LastProbePassMs = 0.0;
		m_LastProbeFallbackVolumes = 0;
		auto shader = m_CurrentShader != nullptr ? m_CurrentShader : pass->GetFirstShader();
		auto mesh = MeshUtil::GetUnitQuad();
		RHICommandList *cmd = Cmd();
		if (shader == nullptr || mesh == nullptr || cmd == nullptr)
			return;
		shader->Bind();
		shader->BindMesh(mesh);
		shader->BindCameraData(packet.camera);
		shader->BindMatrix("u_camera_world", packet.camera.worldMatrix);
		shader->BindFloat("u_ambient", packet.sky.valid && packet.sky.enabled
			? 0.03f + 0.05f * packet.sky.params.daylight : 0.01f);
		const bool ambientWanted = std::any_of(packet.probeVolumes.begin(), packet.probeVolumes.end(),
			[](const PacketProbeVolume &volume) { return volume.skyOcclusion; });
		std::shared_ptr<Texture> ambientSH = ambientWanted && packet.sky.valid && packet.sky.enabled && packet.sky.owner
			? packet.sky.owner->GetAmbientSHTexture() : nullptr;
		shader->BindInt("u_ambient_sh_enabled", ambientSH != nullptr ? 1 : 0);
		static const char *staticNames[] = { "u_probe_sh0", "u_probe_sh1", "u_probe_sh2", "u_probe_sh3",
			"u_probe_sh4", "u_probe_sh5", "u_probe_sh6" };
		static const char *skyNames[] = { "u_probe_sky0", "u_probe_sky1", "u_probe_sky2" };
		for (std::size_t index = packet.probeVolumes.size(); index-- > 0;)
		{
			const PacketProbeVolume &volume = packet.probeVolumes[index];
			ProbeVolumeRHIGeneration::Ptr generation;
			{
				std::lock_guard<std::mutex> lock(volume.resources->Mutex);
				generation = volume.resources->Generation;
			}
			if (generation == nullptr)
			{
				++m_LastProbeFallbackVolumes;
				continue;
			}
			shader->BindFloat("u_bounds_min", volume.boundsMin.x, volume.boundsMin.y, volume.boundsMin.z);
			shader->BindFloat("u_bounds_max", volume.boundsMax.x, volume.boundsMax.y, volume.boundsMax.z);
			shader->BindFloat("u_global_origin", static_cast<float>(volume.globalOrigin.X),
				static_cast<float>(volume.globalOrigin.Y), static_cast<float>(volume.globalOrigin.Z));
			shader->BindFloat("u_indirection_dimensions", static_cast<float>(volume.indirectionDimensions[0]),
				static_cast<float>(volume.indirectionDimensions[1]), static_cast<float>(volume.indirectionDimensions[2]));
			shader->BindFloat("u_atlas_tiles", static_cast<float>(volume.atlasTiles[0]),
				static_cast<float>(volume.atlasTiles[1]), static_cast<float>(volume.atlasTiles[2]));
			shader->BindFloat("u_min_spacing", volume.minSpacing);
			shader->BindFloat("u_level_count", static_cast<float>(volume.levelCount));
			shader->BindFloat("u_normal_bias", volume.normalBias);
			shader->BindInt("u_sky_occlusion", volume.skyOcclusion && generation->GetLayout().HasSky ? 1 : 0);
			shader->BindInt("u_debug_mode", static_cast<int>(volume.debugMode));

			cmd->SetTextureUnitCursor(0);
			cmd->SetTexture("gbuffer_normal", GetTextureByName("gbuffer_normal")->GetRHITexture());
			cmd->SetTexture("gbuffer_depth", GetTextureByName("gbuffer_depth")->GetRHITexture());
			const auto &staticAtlases = generation->GetStaticAtlases();
			for (int i = 0; i < 7; ++i)
				cmd->SetTexture(staticNames[i], staticAtlases[i]);
			const auto &skyAtlases = generation->GetSkyAtlases();
			for (int i = 0; i < 3; ++i)
				cmd->SetTexture(skyNames[i], skyAtlases[i]);
			cmd->SetTexture("u_probe_indirection", generation->GetIndirectionTexture());
			cmd->SetTexture("u_ambient_sh", ambientSH != nullptr ? ambientSH->GetRHITexture() : GetDummyTexture2D()->GetRHITexture());
			cmd->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));
			RenderUtil::Instance()->IncreaseDrawCall();
			RenderUtil::Instance()->IncreaseTriangleCount(static_cast<unsigned int>(mesh->GetIndexCount()));
		}
		shader->UnBind();
		m_LastProbePassMs = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - probeStart).count();
	}

	void DeferredPipeline::DrawQuad(const std::shared_ptr<Pass> &pass, const FramePacket &packet)
	{
		auto shader = m_CurrentShader;
		auto mesh = MeshUtil::GetUnitQuad();

		if (shader == nullptr || shader->GetDirty())
		{
			FURYW << "Failed to draw full screen quad, shader not found!";
			return;
		}
		if (mesh->GetDirty()) mesh->UpdateBuffer();
		if (mesh->GetDirty() || mesh->Indices.GetDirty() || mesh->Indices.GetRHIBuffer() == nullptr) return;

		auto *cmd = Cmd();
		if (cmd == nullptr)
			return;

		shader->Bind();

		shader->BindMesh(mesh);
		shader->BindCameraData(packet.camera);
		shader->BindInt("u_probe_enabled", packet.hdrMode && !packet.probeVolumes.empty() ? 1 : 0);

		// When rendering into the editor's offscreen viewport RT (a
		// non-sRGB RGBA8 FBO), GL_FRAMEBUFFER_SRGB is a no-op, so the
		// lambert shader gamma-encodes its output itself to keep the
		// viewport from rendering too dark. The default-framebuffer path
		// leaves this 0 and lets GL_FRAMEBUFFER_SRGB do the encoding.
		// Only screen-bound passes (no output textures) encode --
		// intermediate composites (e.g. LDR pass_combine -> ldr_composite)
		// must stay linear.
		shader->BindInt("u_gamma_correct",
			(packet.renderTarget != nullptr && pass->GetTextureCount(false) == 0) ? 1 : 0);

		for (unsigned int i = 0; i < pass->GetTextureCount(true); i++)
		{
			auto ptr = pass->GetTextureAt(i, true);
			shader->BindTexture(ptr->GetName(), ptr);
		}

		// Aerial-perspective bindings for the combine pass (no-ops on
		// shaders without these uniforms). Sampler always bound: dummy 3D
		// when no sky is active.
		if (packet.hdrMode && packet.sky.valid && packet.sky.enabled && packet.sky.cameraVolume != nullptr)
		{
			shader->BindInt("u_atmosphere_enabled", 1);
			shader->BindFloat("u_ap_range", packet.sky.params.apRangeKm);
			shader->BindTexture("u_ap_volume", packet.sky.cameraVolume);
			// small sky-ambient lift while a sky drives the scene: keeps
			// away-facing slopes from crushing to pure black (no IBL)
			shader->BindFloat("u_ambient", 0.03f + 0.05f * packet.sky.params.daylight);
		}
		else
		{
			shader->BindInt("u_atmosphere_enabled", 0);
			shader->BindTexture("u_ap_volume", GetDummyTexture3D());
		}

		// Volumetric cloud composite over opaque pixels (sky pixels are
		// composited again in pass_sky, which overwrites them anyway). Bound
		// post-EnsureLutsRender on this thread, so the target is current.
		{
			const bool cloudOn = packet.hdrMode && packet.sky.valid && packet.sky.enabled
				&& packet.sky.params.cloudsEnabled && packet.sky.owner
				&& packet.sky.owner->GetCloudTarget() != nullptr;
			shader->BindInt("u_clouds_enabled", cloudOn ? 1 : 0);
			shader->BindTexture("u_cloud_tex", cloudOn
				? packet.sky.owner->GetCloudTarget() : GetDummyTexture2D());
		}

		cmd->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));

		shader->UnBind();

		RenderUtil::Instance()->IncreaseDrawCall();
		RenderUtil::Instance()->IncreaseTriangleCount(static_cast<unsigned int>(mesh->GetIndexCount()));
	}

	void DeferredPipeline::DrawSky(const std::shared_ptr<Pass> &pass, FramePacket &packet)
	{
		FURY_ZONE;
		// HDR-only feature; no sky -> no draw, hdr_composite untouched.
		if (!packet.hdrMode)
			return;
		if (!packet.sky.valid || !packet.sky.enabled || !packet.sky.owner)
			return;
		auto shader = m_CurrentShader != nullptr ? m_CurrentShader : pass->GetFirstShader();
		if (shader == nullptr || !packet.camera.valid)
			return;

		// LUT/volume/cloud renders bind their own FBOs, so this runs before
		// the pass bind. Combine already called this; per-frame guards make
		// the repeat cheap (static LUTs re-render only on edit frames).
		{
			int rtw = 1280, rth = 720;
			if (pass->GetTextureCount(false) > 0 && pass->GetTextureAt(0, false) != nullptr)
			{
				rtw = pass->GetTextureAt(0, false)->GetWidth();
				rth = pass->GetTextureAt(0, false)->GetHeight();
			}
			packet.sky.owner->EnsureLutsRender(packet.sky.params, packet.camera,
				rtw, rth, GetTextureByName("gbuffer_depth"), packet.frameIndex);
		}

		pass->Bind(false);   // never clear: hdr_composite holds the scene
		shader->Bind();

		auto *cmd = Cmd();
		if (cmd == nullptr)
			return;

		auto mesh = MeshUtil::GetUnitQuad();
		shader->BindMesh(mesh);
		shader->BindCameraData(packet.camera);
		packet.sky.owner->BindAtmosphereUniforms(shader, packet.sky.params);

		for (unsigned int i = 0; i < pass->GetTextureCount(true); i++)
		{
			auto ptr = pass->GetTextureAt(i, true);
			shader->BindTexture(ptr->GetName(), ptr);
		}

		// LUT textures are read from the owner post-EnsureLutsRender: both
		// run on this (GL) thread, so the members are stable here.
		shader->BindTexture("u_skyview_lut", packet.sky.owner->GetSkyViewLut());
		shader->BindTexture("u_transmittance_lut", packet.sky.owner->GetTransmittanceLut());
		shader->BindTexture("u_cloud_tex", packet.sky.params.cloudsEnabled
			? packet.sky.owner->GetCloudTarget() : GetDummyTexture2D());
		shader->BindTexture("u_moon_tex", packet.sky.owner->GetMoonTexture()
			? packet.sky.owner->GetMoonTexture() : GetDummyTexture2D());

		shader->BindFloat("u_sun_ang_cos", cosf(packet.sky.params.sunAngularRadius));
		shader->BindFloat("u_sun_disc_intensity", packet.sky.params.sunDiscIntensity);
		shader->BindFloat("u_moon_dir", packet.sky.params.moonDir.x, packet.sky.params.moonDir.y, packet.sky.params.moonDir.z);
		shader->BindFloat("u_moon_ang_cos", cosf(packet.sky.params.moonAngularRadius));
		shader->BindFloat("u_moon_frame_scale", 1.0f / tanf(packet.sky.params.moonAngularRadius));
		shader->BindFloat("u_moon_intensity", packet.sky.params.moonIntensity);
		shader->BindInt("u_moon_enabled", packet.sky.params.moonEnabled && packet.sky.owner->GetMoonTexture() ? 1 : 0);
		shader->BindInt("u_clouds_enabled", packet.sky.params.cloudsEnabled ? 1 : 0);

		bool oceanHorizon = false;
		for (const auto &po : packet.oceans)
			if (!po.finite) { oceanHorizon = true; break; }
		shader->BindInt("u_ocean_horizon", oceanHorizon ? 1 : 0);

		cmd->SetBlendMode(BlendMode::ALPHA);

		cmd->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));

		shader->UnBind();

		RenderUtil::Instance()->IncreaseDrawCall();
	}

	void DeferredPipeline::DrawOcean(const std::shared_ptr<Pass> &pass, FramePacket &packet)
	{
		FURY_ZONE;
		// HDR-only feature (same constraint as the sky pass).
		if (!packet.hdrMode)
			return;
		if (!packet.camera.valid || packet.oceans.empty())
			return;
		auto shader = m_CurrentShader != nullptr ? m_CurrentShader : pass->GetFirstShader();
		if (shader == nullptr)
			return;

		auto *cmd = Cmd();
		if (cmd == nullptr)
			return;

		// Pre-pass depth copy: shore foam samples the opaque scene depth,
		// which is also this pass's depth attachment (sampling the bound
		// attachment would be a feedback loop). Depth copies go through
		// a blit (RenderUtil::Blit is a color draw).
		Texture::Ptr depthCopy;
		auto depthSrc = GetTextureByName("gbuffer_depth");
		if (depthSrc)
		{
			depthCopy = Texture::GetTemporary(depthSrc->GetWidth(), depthSrc->GetHeight(),
				1, depthSrc->GetFormat(), TextureType::TEXTURE_2D);

			int w = depthSrc->GetWidth();
			int h = depthSrc->GetHeight();
			cmd->Blit(depthSrc->GetRHITexture(), depthCopy->GetRHITexture(), w, h, w, h);
		}

		pass->Bind(false); // never clear: hdr_composite holds the lit scene
		shader->Bind();
		shader->BindCameraData(packet.camera);

		// per-buffer blend: color0 (hdr_composite) alpha-blends; color1
		// (gbuffer_normal) must stay replace or normals get smeared.
		cmd->SetBlendMode(BlendMode::ALPHA);
		cmd->SetBlendEnabled(1, false);
		cmd->SetDepthState(pass->GetCompareMode(), true, true);

		// note: the GetDummyTexture* helpers are free functions in
		// namespace fury (RenderUtil.cpp), not RenderUtil members
		if (depthCopy)
			shader->BindTexture("u_scene_depth", depthCopy);
		else
			shader->BindTexture("u_scene_depth", GetDummyTexture2D());
		shader->BindFloat("u_rt_size", (float)pass->GetTextureAt(0, false)->GetWidth(),
			(float)pass->GetTextureAt(0, false)->GetHeight());

		// dominant directional light for the sun term (BindLight uniforms)
		int sunIndex = -1;
		for (int li = 0; li < (int)packet.lights.size(); ++li)
		{
			if (packet.lights[li].type == LightType::DIRECTIONAL)
			{
				sunIndex = li;
				break;
			}
		}
		if (sunIndex >= 0)
		{
			shader->BindLightData(packet.lights[sunIndex]);
			shader->BindInt("u_light_valid", 1);
		}
		else
		{
			shader->BindInt("u_light_valid", 0);
		}

		// CSM shadow-receive from the frame's sun map (transparent
		// pass reads the same caches)
		int shadowType = 0;
		if (sunIndex >= 0)
		{
			const auto &sr = packet.shadowResults[sunIndex];
			if (sr.texture && sr.csm.size() == 4)
			{
				shader->BindTexture("shadow_buffer_csm", sr.texture);
				shader->BindMatrices("shadow_matrix_csm", 4, sr.csm.data());
				shader->BindFloat("shadow_far", sr.shadowFar.x,
					sr.shadowFar.y, sr.shadowFar.z, sr.shadowFar.w);
				shader->BindInt("u_csm_count", packet.csmSplitCount);
				shadowType = 3;
			}
		}
		if (shadowType == 0)
			shader->BindTexture("shadow_buffer_csm", GetDummyTexture2DArray());
		shader->BindInt("u_shadow_type", shadowType);

		// aerial perspective volume (same source as PbrCombine)
		if (packet.sky.valid && packet.sky.enabled && packet.sky.owner)
		{
			// post-EnsureLutsRender members (same thread): valid once the
			// sky pass ran this frame; dummy fallbacks otherwise.
			auto camVolume = packet.sky.owner->GetCameraVolume();
			auto skyView = packet.sky.owner->GetSkyViewLut();
			shader->BindTexture("u_ap_volume", camVolume ? camVolume : GetDummyTexture3D());
			shader->BindTexture("u_skyview_lut", skyView ? skyView : GetDummyTexture2D());
			shader->BindInt("u_atmosphere_enabled", camVolume ? 1 : 0);
			shader->BindFloat("u_ap_range", packet.sky.params.apRangeKm);
			shader->BindFloat("u_bottom_radius", packet.sky.params.bottomRadiusKm);
			shader->BindFloat("u_view_height", packet.sky.params.viewHeightKm);
			// sky-view LUT lookups are sun-relative; at night the dominant
			// light is the moon
			shader->BindFloat("u_sun_dir", packet.sky.params.sunDir.x,
				packet.sky.params.sunDir.y, packet.sky.params.sunDir.z);
		}
		else
		{
			shader->BindTexture("u_ap_volume", GetDummyTexture3D());
			shader->BindInt("u_atmosphere_enabled", 0);
			shader->BindTexture("u_skyview_lut", GetDummyTexture2D());
			shader->BindFloat("u_bottom_radius", 6360.0f);
			shader->BindFloat("u_view_height", 0.0f);
			shader->BindFloat("u_sun_dir", 0.0f, 1.0f, 0.0f);
		}

		Vector4 camPos = packet.camera.worldPos;
		// camera-radial band fades are centered on the camera (VS)
		shader->BindFloat("u_cam_xz", camPos.x, camPos.z);
		for (const auto &po : packet.oceans)
		{
			auto waves = po.waves;
			bool valid = waves && waves->IsValid();
			if (valid)
			{
				for (int i = 0; i < waves->GetBandCount(); ++i)
				{
					const auto &band = waves->GetBand(i);
					if (!band.DispTexture || !band.NrmTexture)
					{
						valid = false;
						break;
					}
				}
			}

			shader->BindFloat("u_water_level", po.nodePos.y + po.waterLevel);
			shader->BindFloat("u_time", po.waveTime);
			shader->BindInt("u_waves_valid", valid ? 1 : 0);

			if (valid)
			{
				// roles by tile (bands are sorted tile-ascending at load):
				// swell = largest, chop = smallest when a 3rd cascade exists,
				// ripple = the one in between. The chop band contributes
				// normals + foam only (no vertex displacement).
				const int bandCount = waves->GetBandCount();
				const auto &swellBand = waves->GetBand(bandCount - 1);
				const auto &rippleBand = waves->GetBand(bandCount >= 3 ? 1 : 0);
				const bool hasChop = bandCount >= 3;
				const auto &chopBand = waves->GetBand(0);

				shader->BindFloat("u_loop_seconds", waves->GetLoopSeconds());
				shader->BindFloat("u_frames", (float)waves->GetFrameCount());
				shader->BindFloat("u_swell_tile", swellBand.TileCm);
				shader->BindFloat("u_ripple_tile", rippleBand.TileCm);
				shader->BindTexture("u_disp_swell", swellBand.DispTexture);
				shader->BindTexture("u_disp_ripple", rippleBand.DispTexture);
				shader->BindTexture("u_nrm_swell", swellBand.NrmTexture);
				shader->BindTexture("u_nrm_ripple", rippleBand.NrmTexture);
				shader->BindInt("u_chop_valid", hasChop ? 1 : 0);
				if (hasChop)
				{
					shader->BindFloat("u_chop_tile", chopBand.TileCm);
					shader->BindTexture("u_nrm_chop", chopBand.NrmTexture);
				}
				else
				{
					shader->BindFloat("u_chop_tile", 300.0f);
					shader->BindTexture("u_nrm_chop", GetDummyTexture2DArray());
				}
			}
			else
			{
				shader->BindFloat("u_loop_seconds", 12.0f);
				shader->BindFloat("u_frames", 32.0f);
				shader->BindFloat("u_swell_tile", 10000.0f);
				shader->BindFloat("u_ripple_tile", 800.0f);
				shader->BindTexture("u_disp_swell", GetDummyTexture2DArray());
				shader->BindTexture("u_disp_ripple", GetDummyTexture2DArray());
				shader->BindTexture("u_nrm_swell", GetDummyTexture2DArray());
				shader->BindTexture("u_nrm_ripple", GetDummyTexture2DArray());
				shader->BindInt("u_chop_valid", 0);
				shader->BindFloat("u_chop_tile", 300.0f);
				shader->BindTexture("u_nrm_chop", GetDummyTexture2DArray());
			}

			shader->BindFloat("u_absorb_color", po.absorb.r, po.absorb.g, po.absorb.b);
			shader->BindFloat("u_scatter_color", po.scatter.r, po.scatter.g, po.scatter.b);
			shader->BindFloat("u_roughness", po.roughness);
			// always the true roughness: the SSAO water gate reads the same
			// gbuffer alpha as SSR (SSR's own roughness < 0.95 gate is
			// unaffected), so SSR-off water must not write 1.0 here
			shader->BindFloat("u_ssr_roughness", po.roughness);
			shader->BindFloat("u_normal_strength", po.normalStrength);
			shader->BindFloat("u_foam_amount", po.foamAmount);
			shader->BindFloat("u_shore_foam_depth", po.shoreFoamDepthCm);
			shader->BindFloat("u_wind_speed", po.windSpeed);
			shader->BindInt("u_debug_view", (int)po.debugView);
			shader->BindFloat("u_disp_debug_scale", 0.02f);

			// camera-radial band fades: ranges derive from the ring radii;
			// the legacy per-piece uniforms survive as multipliers (1 = on)
			shader->BindFloat("u_fade_ranges", po.fadeRanges.x, po.fadeRanges.y,
				po.fadeRanges.z, po.fadeRanges.w);
			shader->BindFloat("u_swell_fade", 1.0f);
			shader->BindFloat("u_ripple_fade", 1.0f);

			// distance fog converges far water to the sky horizon color;
			// fully fogged at the skirt radius so the far edge never reads.
			// The start follows the last ring's outer radius (never below
			// 1 km): with more rings the detailed band reaches further, and
			// a fixed start left a hard fog band against it.
			float fogStart = std::max(100000.0f, po.fadeRanges.w);
			// a far plane inside the skirt clips the water early: finish the
			// fog there so the clipped edge still meets the sky
			float fogEnd = std::min(std::max(po.skirtRadiusCm, fogStart * 1.01f),
				std::max(packet.camera.farClip, fogStart * 1.01f));
			shader->BindFloat("u_fog_start", fogStart);
			shader->BindFloat("u_fog_end", fogEnd);

			// debug view 3: ring-LOD wireframe via polygon mode (no CPU
			// line lists; restored right after this ocean's draws)
			bool wireframe = po.debugView == 3;
			if (wireframe)
				cmd->SetFillMode(RHIFillMode::WIREFRAME);

			if (po.finite)
			{
				auto mesh = po.finiteMesh;
				if (!mesh)
					continue;
				shader->BindFloat("u_world_origin", po.nodePos.x, po.nodePos.y, po.nodePos.z);
				shader->BindFloat("u_y_offset", 0.0f);
				shader->BindFloat("u_debug_color", 0.2f, 0.9f, 0.9f);
				mesh->UpdateBuffer();
				shader->BindMesh(mesh);
				cmd->DrawIndexed(static_cast<unsigned int>(mesh->GetIndexCount()));
				RenderUtil::Instance()->IncreaseDrawCall();
			}
			else
			{
				// per-piece wireframe colors: center white, rings cycle, skirt gray
				static const float kPieceColors[][3] = {
					{ 1.0f, 1.0f, 1.0f }, { 0.95f, 0.6f, 0.2f }, { 0.3f, 0.9f, 0.4f },
					{ 0.35f, 0.6f, 1.0f }, { 0.9f, 0.4f, 0.9f }, { 0.5f, 0.5f, 0.5f }
				};
				int pieceIndex = 0;
				for (const auto &piece : po.pieces)
				{
					if (!piece.mesh)
						continue;
					const float *pc = kPieceColors[std::min<int>(piece.isSkirt ? 5 : pieceIndex, 5)];
					shader->BindFloat("u_world_origin", piece.origin.x, piece.origin.y, piece.origin.z);
					shader->BindFloat("u_y_offset", piece.yOffset);
					shader->BindFloat("u_debug_color", pc[0], pc[1], pc[2]);
					piece.mesh->UpdateBuffer();
					shader->BindMesh(piece.mesh);
					cmd->DrawIndexed(static_cast<unsigned int>(piece.mesh->GetIndexCount()));
					RenderUtil::Instance()->IncreaseDrawCall();
					++pieceIndex;
				}
			}

			if (wireframe)
				cmd->SetFillMode(RHIFillMode::SOLID);
		}

		// restore: blend/depth state leaves with the pass
		cmd->SetBlendEnabled(0, false);
		cmd->SetDepthState(pass->GetCompareMode(), true, true);
		shader->UnBind();

		if (depthCopy)
			Texture::ReleaseTemporary(depthCopy);
	}

	std::shared_ptr<Texture> DeferredPipeline::GetLightingOutputTexture(bool hdrMode) const
	{
		// hdr_composite (HDR) or ldr_composite (LDR), with fallbacks
		// for legacy pipelines that predate the composite textures.
		Texture::Ptr sourceTex = nullptr;
		if (hdrMode)
		{
			sourceTex = GetTextureByName("hdr_composite");
			if (!sourceTex) sourceTex = GetTextureByName("hdr_light");
			if (!sourceTex) sourceTex = GetTextureByName("gbuffer_light");
		}
		else
		{
			sourceTex = GetTextureByName("ldr_composite");
			if (!sourceTex) sourceTex = GetTextureByName("hdr_composite");
			if (!sourceTex) sourceTex = GetTextureByName("gbuffer_light");
			if (!sourceTex) sourceTex = GetTextureByName("hdr_light");
		}
		return sourceTex;
	}

	void DeferredPipeline::RunPostProcessChain(FramePacket &packet)
	{
		FURY_ZONE;
		if (packet.chain.empty()) return;
		if (!packet.camera.valid) return;

		// Chain input: the pipeline's lighting output texture.
		Texture::Ptr sourceTex = GetLightingOutputTexture(packet.hdrMode);
		if (!sourceTex)
		{
			FURYW << "RunPostProcessChain: no lighting output texture "
					 "found (gbuffer_light/hdr_composite) -- chain skipped";
			return;
		}

		// Ping-pong texture dims match the source. Chain effects
		// produce a same-size intermediate.
		const int W = sourceTex->GetWidth() > 0 ? sourceTex->GetWidth() : 1280;
		const int H = sourceTex->GetHeight() > 0 ? sourceTex->GetHeight() : 720;
		const TextureFormat fmt = sourceTex->GetFormat();

		// Ping-pong via the temp pool: fresh temp per intermediate
		// step, each read texture released after its consuming draw --
		// read and write never alias, nothing leaks.
		Texture::Ptr readTex = sourceTex;

		auto quad = MeshUtil::GetUnitQuad();
		const RHIRenderTargetSetRef chainSet =
			packet.renderTarget != nullptr ? packet.renderTarget->GetTargetSet() : nullptr;
		const bool toRT = (chainSet != nullptr);

		// A throwaway Pass we configure once to host each temp
		// texture as an FBO color attachment. Pass owns the FBO +
		// viewport wiring so we don't have to repeat the GL calls
		// per effect.
		auto chainPass = Pass::Create("ChainFBO");
		chainPass->SetBlendMode(BlendMode::REPLACE);
		chainPass->SetClearMode(ClearMode::COLOR);
		chainPass->SetClearColor(Color(0, 0, 0, 1));

		auto *cmd = Cmd();
		if (cmd == nullptr)
			return;

		// Final-write target: editor offscreen RT or default FB. The
		// current target + viewport are restored after the chain.
		cmd->PushRenderTarget();

		auto bindScreenFBO = [&]()
		{
			if (toRT)
			{
				cmd->BeginRenderTargets(chainSet, ClearMode::NONE, Color(0, 0, 0, 1));
			}
			else
			{
				// Final blit: track the live window, not the source's 1280x720.
				cmd->BeginBackbuffer(packet.windowW > 0 ? packet.windowW : W,
					packet.windowH > 0 ? packet.windowH : H, ClearMode::NONE, Color(0, 0, 0, 1));
			}
		};

		for (size_t i = 0; i < packet.chain.size(); ++i)
		{
			auto &effect = packet.chain[i];
			if (!effect) continue;
			const bool isLast = (i + 1 == packet.chain.size());

			// Compile shader on first use (cached by path+mode); LDR variants get the `LDR` define via a `|ldr`-suffixed key so effects can branch on HDR-only data -- e.g. SSR falls back to u_ldr_roughness when Lambert packs no roughness in normal.a.
			std::string shaderKey = effect->GetShaderPath();
			if (!packet.hdrMode)
				shaderKey += "|ldr";
			auto shader = GetShaderByName(shaderKey);
			if (!shader)
			{
				shader = Shader::Create(shaderKey, ShaderType::OTHER);
				for (const auto &d : effect->GetShaderDefines())
					shader->AddDefine(d);
				if (!packet.hdrMode)
					shader->AddDefine("LDR");
				if (!shader->LoadAndCompile(effect->GetShaderPath()))
				{
					FURYE << "RunPostProcessChain: failed to compile effect '"
						  << effect->GetName() << "' (" << effect->GetShaderPath() << ")";
					continue;
				}
				m_EntityManager->Add(shader);
			}

			// Resolve inputs before acquiring the write target so a
			// missing reserved texture skips the effect without leaking
			// a temp. `$`-prefixed names are reserved pipeline textures
			// bound read-only ($scene = previous chain output,
			// $gbuffer_* = G-buffer, $hdr_light/$ldr_composite =
			// lighting targets); plain names keep the legacy behavior
			// (previous output). Sampler uniform = name without `$`.
			std::vector<std::pair<std::string, Texture::Ptr>> resolvedInputs;
			bool missingInput = false;
			for (const auto &inputName : effect->GetInputs())
			{
				if (!inputName.empty() && inputName[0] == '$')
				{
					// $-prefix resolves against named textures (or the current frame); bare names reuse the stage output.
					Texture::Ptr reserved = (inputName == "$scene")
						? readTex : GetTextureByName(inputName.substr(1));
					if (!reserved)
					{
						FURYW << "RunPostProcessChain: effect '" << effect->GetName()
							  << "' input '" << inputName << "' not found -- effect skipped";
						missingInput = true;
						break;
					}
					resolvedInputs.emplace_back(inputName.substr(1), reserved);
				}
				else
				{
					resolvedInputs.emplace_back(inputName, readTex);
				}
			}
			if (missingInput)
				continue;

			// Final write goes to the screen/RT directly; earlier
			// steps write into a freshly-acquired temp via chainPass.
			int writeW, writeH;
			Texture::Ptr writeTex = nullptr;
			if (isLast)
			{
				bindScreenFBO();
				if (toRT)
				{
					writeW = packet.renderTarget->GetWidth();
					writeH = packet.renderTarget->GetHeight();
				}
				else
				{
					// u_rt_size mirrors the live viewport (FXAA/CRT need it).
					writeW = packet.windowW > 0 ? packet.windowW : W;
					writeH = packet.windowH > 0 ? packet.windowH : H;
				}
			}
			else
			{
				writeTex = Texture::GetTemporary(W, H, 0, fmt, TextureType::TEXTURE_2D);
				chainPass->RemoveAllTextures();
				chainPass->AddTexture(writeTex, false);
				chainPass->Bind(false);
				writeW = W;
				writeH = H;
			}

			shader->Bind();
			shader->BindMesh(quad);
			shader->BindCameraData(packet.camera);

			// Chain draws are full-screen REPLACES -- never inherit
			// pipeline state. Without this, the screen-bound final
			// effect runs with whatever the last pass left behind:
			// pass_transparent exits with GL_BLEND + glBlendFunc(ONE,
			// ONE) from its additive light loop, so a single-effect
			// chain (e.g. [ACES]) ADDED its output into the render
			// target every frame -- the "disable FXAA -> progressive
			// overexposure" bug. Multi-effect chains only looked clean
			// because the intermediate chainPass->Bind(REPLACE) reset
			// the blend state before the final draw.
			cmd->SetRasterState(BlendMode::REPLACE, CompareMode::LESS, false, false, CullMode::NONE);

			// u_rt_size: pixels (FXAA + CRT need it for fwidth /
			// scanline frequency).
			shader->BindFloat("u_rt_size", (float)writeW, (float)writeH);

			// The final effect encodes only when the target does not.
			shader->BindInt("u_gamma_correct",
				isLast && (toRT || !GRHIDevice->GetCapabilities().BackbufferSRGB) ? 1 : 0);

			for (const auto &kv : resolvedInputs)
				shader->BindTexture(kv.first, kv.second);


			// Apply the effect's declared default uniforms, then this
			// entry's per-instance overrides (only names the effect
			// declares; unknown override names are ignored).
			for (const auto &kv : effect->GetUniforms())
			{
				auto &u = kv.second;
				if (!u) continue;
				u->Bind(kv.first);
			}
			if (i < packet.chainOverrides.size())
			{
				for (const auto &kv : packet.chainOverrides[i])
				{
					if (!kv.second) continue;
					if (effect->GetUniforms().find(kv.first) == effect->GetUniforms().end())
						continue;
					kv.second->Bind(kv.first);
				}
			}

			RenderMetrics::RecordPass();
			cmd->DrawIndexed(static_cast<unsigned int>(quad->Indices.Data.size()));

			shader->UnBind();

			RenderUtil::Instance()->IncreaseDrawCall();
			RenderUtil::Instance()->IncreaseTriangleCount(static_cast<unsigned int>(quad->Indices.Data.size()));

			if (!isLast)
				chainPass->UnBind();

			// Release the previous read texture if it was a temp
			// (sourceTex is owned by the pipeline entity manager;
			// don't release it). On the final step writeTex is
			// nullptr, so readTex becomes null and nothing dangles.
			if (readTex != sourceTex)
				Texture::ReleaseTemporary(readTex);

			readTex = writeTex;
		}

		// Restore default FB + viewport so subsequent draws (editor
		// debug overlay, GUI) render against the original target.
		// Render state goes back to the engine's boring defaults
		// (depth on, blend off) -- DrawDebug and ImGui set their own
		// state on top of this.
		cmd->PopRenderTarget();
		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::LESS, true, true, CullMode::NONE);
	}

	void DeferredPipeline::DrawEffectDebugView(const std::string &effectName, FramePacket &packet)
	{
		if (!packet.camera.valid) return;

		auto effect = PostProcessRegistry::Get(effectName);
		if (!effect)
		{
			SetDebugViewTexture(nullptr);
			return;
		}

		Texture::Ptr sourceTex = GetLightingOutputTexture(packet.hdrMode);
		if (!sourceTex)
		{
			SetDebugViewTexture(nullptr);
			return;
		}

		// (Re)allocate the debug texture at the composite's size. The
		// entity manager owns it by name so the Profiler's GBuffer tab
		// finds it like any pipeline texture.
		const int W = sourceTex->GetWidth() > 0 ? sourceTex->GetWidth() : 1280;
		const int H = sourceTex->GetHeight() > 0 ? sourceTex->GetHeight() : 720;
		auto debugTex = GetTextureByName("debug_view");
		if (!debugTex || debugTex->GetWidth() != W || debugTex->GetHeight() != H)
		{
			debugTex = Texture::Create("debug_view");
			debugTex->CreateEmpty(W, H, 0, TextureFormat::RGBA8, TextureType::TEXTURE_2D);
			m_EntityManager->Add(debugTex);
		}

		// DEBUG_VIEW variant of the effect shader (own cache key).
		std::string shaderKey = effect->GetShaderPath() + "|debug";
		if (!packet.hdrMode) shaderKey += "|ldr";
		auto shader = GetShaderByName(shaderKey);
		if (!shader)
		{
			shader = Shader::Create(shaderKey, ShaderType::OTHER);
			for (const auto &d : effect->GetShaderDefines())
				shader->AddDefine(d);
			shader->AddDefine("DEBUG_VIEW");
			if (!packet.hdrMode)
				shader->AddDefine("LDR");
			if (!shader->LoadAndCompile(effect->GetShaderPath()))
			{
				FURYE << "DrawEffectDebugView: failed to compile debug view for '"
					  << effect->GetName() << "'";
				SetDebugViewTexture(nullptr);
				return;
			}
			m_EntityManager->Add(shader);
		}

		// Resolve inputs exactly like the chain runner ($-prefixed
		// reserved names; $scene / plain names = lighting output).
		std::vector<std::pair<std::string, Texture::Ptr>> resolvedInputs;
		for (const auto &inputName : effect->GetInputs())
		{
			if (!inputName.empty() && inputName[0] == '$')
			{
				Texture::Ptr reserved = (inputName == "$scene")
					? sourceTex : GetTextureByName(inputName.substr(1));
				if (!reserved)
				{
					FURYW << "DrawEffectDebugView: effect '" << effect->GetName()
						  << "' input '" << inputName << "' not found -- view skipped";
					SetDebugViewTexture(nullptr);
					return;
				}
				resolvedInputs.emplace_back(inputName.substr(1), reserved);
			}
			else
			{
				resolvedInputs.emplace_back(inputName, sourceTex);
			}
		}

		// Render into the debug texture. Same state rules as the
		// chain: fullscreen replace, never inherit pass state.
		auto *cmd = Cmd();
		if (cmd == nullptr)
		{
			SetDebugViewTexture(nullptr);
			return;
		}
		// DrawDebug's line draws leave the tracked primitive mode behind.
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->PushRenderTarget();

		auto debugPass = Pass::Create("DebugViewFBO");
		debugPass->SetBlendMode(BlendMode::REPLACE);
		debugPass->SetClearMode(ClearMode::COLOR);
		debugPass->AddTexture(debugTex, false);
		debugPass->Bind(false);

		auto quad = MeshUtil::GetUnitQuad();
		shader->Bind();
		shader->BindMesh(quad);
		shader->BindCameraData(packet.camera);
		shader->BindFloat("u_rt_size", (float)W, (float)H);
		// The debug texture is displayed as-is by ImGui (non-sRGB):
		// encode here so the view matches the viewport's brightness.
		shader->BindInt("u_gamma_correct", 1);

		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::LESS, false, false, CullMode::NONE);

		for (const auto &kv : resolvedInputs)
			shader->BindTexture(kv.first, kv.second);

		// Descriptor defaults, then the scene entry's overrides (so
		// the Edit dialog tunes the debug view live). The packet's
		// chain/overrides come from the same renderSettings the old
		// code re-read here.
		for (const auto &kv : effect->GetUniforms())
		{
			auto &u = kv.second;
			if (!u) continue;
			u->Bind(kv.first);
		}
		for (size_t ci = 0; ci < packet.chain.size() && ci < packet.chainOverrides.size(); ++ci)
		{
			if (!packet.chain[ci] || packet.chain[ci]->GetName() != effectName)
				continue;
			for (const auto &kv : packet.chainOverrides[ci])
			{
				if (!kv.second) continue;
				if (effect->GetUniforms().find(kv.first) == effect->GetUniforms().end())
					continue;
				kv.second->Bind(kv.first);
			}
			break;
		}

		cmd->DrawIndexed(static_cast<unsigned int>(quad->Indices.Data.size()));

		shader->UnBind();
		debugPass->UnBind();

		cmd->PopRenderTarget();
		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::LESS, true, true, CullMode::NONE);

		RenderUtil::Instance()->IncreaseDrawCall();
		RenderUtil::Instance()->IncreaseTriangleCount(static_cast<unsigned int>(quad->Indices.Data.size()));

		SetDebugViewTexture(debugTex);
	}

}
