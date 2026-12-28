#include <algorithm>
#include <functional>
#include <sstream>

#include "Fury/BoxBounds.h"
#include "Fury/Archive.h"
#include "Fury/Color.h"
#include "Fury/BuoyancyComponent.h"
#include "Fury/Camera.h"
#include "Fury/Engine.h"
#include "Fury/Log.h"
#include "Fury/Light.h"
#include "Fury/InlineShaderSources.h"
#include "Fury/EnumUtil.h"
#include "Fury/EntityManager.h"
#include "Fury/PostProcessEffect.h"
#include "Fury/PostProcessRegistry.h"
#include "Fury/Profiler.h"
#include "Fury/RenderSettings.h"
#include "Fury/Uniform.h"
#include "Fury/Scene.h"
#include "Fury/FileUtil.h"
#include "Fury/Frustum.h"
#include "Fury/RHI/RHICommandList.h"
#include "Fury/RHI/RHIDevice.h"
#include "Fury/GLLoader.h"
#include "Fury/InstancedMeshRender.h"
#include "Fury/InstancedMeshStreamer.h"
#include "Fury/Material.h"
#include "Fury/MathUtil.h"
#include "Fury/Mesh.h"
#include "Fury/MeshRender.h"
#include "Fury/MeshUtil.h"
#include "Fury/Pipeline.h"

#include "Fury/FramePacket.h"
#include "Fury/Pass.h"
#include "Fury/RenderTarget.h"
#include "Fury/RenderUtil.h"
#include "Fury/RenderQuery.h"
#include "Fury/SceneManager.h"
#include "Fury/SceneNode.h"
#include "Fury/ShadowAtlasPlanner.h"
#include "Fury/OcTree.h"
#include "Fury/PhysicsWorld.h"
#include "Fury/Shader.h"
#include "Fury/SphereBounds.h"
#include "Fury/Texture.h"

namespace fury
{
	Pipeline::Ptr Pipeline::Active = nullptr;

	namespace
	{
		template<typename T>
		void SerializePipelineAssets(Archive& ar, const char* name,
			const std::shared_ptr<EntityManager>& manager)
		{
			if (!ar.EnterArray(name)) return;
			manager->ForEach<T>([&](const std::shared_ptr<T>& ptr) -> bool
			{
				if (ar.EnterObject())
				{
					ptr->Serialize(ar);
					ar.LeaveObject();
				}
				return ar.IsValid();
			});
			ar.LeaveArray();
		}
	}

	Pipeline::Pipeline(const std::string &name) : Entity(name)
	{
		m_TypeIndex = typeid(Pipeline);

		m_SharedPass = Pass::Create("SharedPass");

		m_OffsetMatrix = Matrix4({
			0.5, 0.0, 0.0, 0.0,
			0.0, 0.5, 0.0, 0.0,
			0.0, 0.0, 0.5, 0.0,
			0.5, 0.5, 0.5, 1.0
		});

		m_Switches.reset();

		m_EntityManager = EntityManager::Create();
	}

	Pipeline::~Pipeline()
	{
		FURYD << "Pipeline " << m_Name << " destoried!";
	}

	void Pipeline::Serialize(Archive& ar)
	{
		Entity::SerializeFields(ar);
		if (ar.IsLoading())
		{
			m_EntityManager->RemoveAll<Texture>();
			m_EntityManager->RemoveAll<Shader>();
			m_EntityManager->RemoveAll<Pass>();
			m_SortedPasses.clear();
		}

		if (ar.IsLoading())
		{
			if (ar.EnterArray("textures"))
			{
				for (size_t i = 0; i < ar.GetArraySize(); ++i)
				{
					ar.SetArrayIndex(i);
					if (!ar.EnterObject()) continue;
					std::string name;
					ar << Required("name", name);
					auto texture = Texture::Create(name);
					texture->Serialize(ar);
					if (!m_EntityManager->Add(texture) && !texture->GetPath().empty())
						FURYW << "Pipeline: duplicate texture path '" << texture->GetPath()
							  << "' -- first registered entry wins";
					ar.LeaveObject();
				}
				ar.LeaveArray();
			}
			if (ar.EnterArray("shaders"))
			{
				for (size_t i = 0; i < ar.GetArraySize(); ++i)
				{
					ar.SetArrayIndex(i);
					if (!ar.EnterObject()) continue;
					std::string name;
					std::vector<std::string> defines;
					ar << Required("name", name);
					ar << Optional("defines", defines);
					if (GRHIDevice != nullptr && GRHIDevice->GetBackend() == RHIBackend::D3D12
						&& std::find(defines.begin(), defines.end(), "SHADOW_ATLAS") != defines.end())
					{
						ar.LeaveObject();
						continue;
					}
					bool skip = !InstancedMeshStreamer::Get().SSBOAvailable() &&
						std::find(defines.begin(), defines.end(), "INSTANCE_SSBO") != defines.end();
					if (skip)
					{
						FURYD << "Pipeline: skipping INSTANCE_SSBO shader '" << name << "' (no SSBO support)";
						ar.LeaveObject();
						continue;
					}
					// Declares #version 430; backends without storage buffers cannot compile it.
					if (!InstancedMeshStreamer::Get().SSBOAvailable()
						&& (name == "clustered_lighting_shader" || name == "clustered_atlas_shader"))
					{
						FURYD << "Pipeline: skipping clustered lighting shader '" << name << "' (no SSBO support)";
						ar.LeaveObject();
						continue;
					}
					auto shader = Shader::Create(name, ShaderType::OTHER);
					shader->Serialize(ar);
					m_EntityManager->Add(shader);
					ar.LeaveObject();
				}
				ar.LeaveArray();
			}
			if (ar.EnterArray("passes"))
			{
				for (size_t i = 0; i < ar.GetArraySize(); ++i)
				{
					ar.SetArrayIndex(i);
					if (!ar.EnterObject()) continue;
					std::string name;
					ar << Required("name", name);
					auto pass = Pass::Create(name);
					pass->Serialize(ar);
					m_EntityManager->Add(pass);
					ar.LeaveObject();
				}
				ar.LeaveArray();
			}
			return;
		}

		SerializePipelineAssets<Texture>(ar, "textures", m_EntityManager);
		SerializePipelineAssets<Shader>(ar, "shaders", m_EntityManager);
		SerializePipelineAssets<Pass>(ar, "passes", m_EntityManager);
	}


	std::shared_ptr<EntityManager> Pipeline::GetEntityManager() const
	{
		return m_EntityManager;
	}

	void Pipeline::SetSwitch(PipelineSwitch key, bool value)
	{
		m_Switches.set((unsigned int)key, value);
	}

	bool Pipeline::IsSwitchOn(PipelineSwitch key)
	{
		return m_Switches.test((unsigned int)key);
	}

	bool Pipeline::IsSwitchOn(std::initializer_list<PipelineSwitch> list, bool any)
	{
		for (auto key : list)
		{
			bool value = IsSwitchOn(key);
			if (any)
			{
				if (value)
					return true;
			}
			else
			{
				if (!value)
					return false;
			}
		}
		return any ? false : true;
	}

	void Pipeline::SetHDRMode(bool value)
	{
		m_HDRMode = value;
	}

	bool Pipeline::IsHDRMode() const
	{
		return m_HDRMode;
	}

	bool Pipeline::IsClusteredLightingEffective() const
	{
		return m_ClusteredLightingState.load() == 1;
	}

	const char *Pipeline::GetClusteredLightingDiagnostic() const
	{
		switch (m_ClusteredLightingState.load())
		{
		case 2: return "the active backend lacks the required clustered feature set";
		case 3: return "required clustered shaders or resources are unavailable";
		default: return "";
		}
	}

	void Pipeline::SetActiveChain(const std::vector<std::shared_ptr<PostProcessEffect>> &chain)
	{
		m_ActiveChain = chain;
	}

	const std::vector<std::shared_ptr<PostProcessEffect>> &Pipeline::GetActiveChain() const
	{
		return m_ActiveChain;
	}

	void Pipeline::ApplyRenderSettings(const RenderSettings &settings)
	{
		m_HDRMode = settings.IsHDR();
		SetSwitch(PipelineSwitch::CLUSTERED_LIGHTING, settings.IsClusteredLighting());
		SetSwitch(PipelineSwitch::CASCADED_SHADOW_MAP, settings.IsCascadedShadowMap());
		SetSwitch(PipelineSwitch::VEGETATION_PREZ, settings.IsVegetationPreZ());

		// Chain resolution. Entry order in the scene file is IGNORED
		// by design: effects run in the engine-owned canonical order
		// (stage, order, name -- see PostProcessRegistry::GetSortedAll),
		// users only toggle them on/off. Tonemapping is not a user
		// choice either: exactly one tonemap-stage effect runs in HDR
		// (auto-injected when missing, duplicates dropped) and none in
		// LDR (stripped). Duplicate names collapse (first enabled
		// wins) so old scenes saved with dupes can't double-apply.
		std::vector<std::shared_ptr<PostProcessEffect>> resolved;
		std::vector<std::unordered_map<std::string, std::shared_ptr<UniformBase>>> overrides;
		std::unordered_map<std::string, bool> seen;
		bool haveTonemap = false;
		for (const auto &entry : settings.GetChain())
		{
			auto effect = PostProcessRegistry::Get(entry.effectName);
			if (!effect)
			{
				if (entry.enabled)
					FURYW << "Pipeline::ApplyRenderSettings: postprocess effect '"
						  << entry.effectName
						  << "' is not registered; skipping (scene still loads)";
				continue;
			}
			if (seen.count(entry.effectName))
				continue;
			seen[entry.effectName] = true;

			if (effect->GetStage() == PostProcessStage::TONEMAP)
			{
				// Tonemap follows the HDR switch, not the entry's
				// enabled flag: keep it in HDR even when the saved
				// entry is disabled, drop it in LDR even when enabled.
				if (!m_HDRMode)
					continue;
				if (haveTonemap)
				{
					FURYW << "Pipeline::ApplyRenderSettings: multiple tonemap-stage "
						 "effects in chain; keeping the first, dropping '"
					  << entry.effectName << "'";
					continue;
				}
				haveTonemap = true;
				resolved.push_back(effect);
				overrides.push_back(entry.uniformOverrides);
				continue;
			}

			if (!entry.enabled)
				continue;
			resolved.push_back(effect);
			overrides.push_back(entry.uniformOverrides);
		}

		// HDR without a tonemap entry: inject ACES so HDR output is
		// always tonemapped. Uniform overrides from a saved (disabled)
		// ACES entry ride along, so exposure edits survive toggles.
		if (m_HDRMode && !haveTonemap)
		{
			if (auto aces = PostProcessRegistry::Get("ACES"))
			{
				resolved.push_back(aces);
				std::unordered_map<std::string, std::shared_ptr<UniformBase>> acesOverrides;
				for (const auto &entry : settings.GetChain())
				{
					if (entry.effectName == "ACES")
					{
						acesOverrides = entry.uniformOverrides;
						break;
					}
				}
				overrides.push_back(std::move(acesOverrides));
			}
			else
			{
				static bool warnedOnce = false;
				if (!warnedOnce)
				{
					FURYW << "Pipeline::ApplyRenderSettings: HDR is on but no ACES "
						 "effect is registered -- output will not be tonemapped!";
					warnedOnce = true;
				}
			}
		}

		// Canonical order: (stage, order, name). Overrides stay
		// index-aligned with their effect.
		std::vector<size_t> order(resolved.size());
		for (size_t i = 0; i < order.size(); ++i) order[i] = i;
		std::sort(order.begin(), order.end(), [&](size_t a, size_t b)
		{
			auto ea = resolved[a], eb = resolved[b];
			if (ea->GetStage() != eb->GetStage())
				return ea->GetStage() < eb->GetStage();
			if (ea->GetOrder() != eb->GetOrder())
				return ea->GetOrder() < eb->GetOrder();
			return ea->GetName() < eb->GetName();
		});

		m_ActiveChain.clear();
		m_ActiveChainOverrides.clear();
		for (size_t i : order)
		{
			m_ActiveChain.push_back(resolved[i]);
			m_ActiveChainOverrides.push_back(std::move(overrides[i]));
		}
	}

	bool Pipeline::HasHDRComposite() const
	{
		// The HDR pipeline JSON declares a `hdr_composite` rgba16f
		// target that holds lighting * diffuse before tonemapping.
		// Its presence is what tells the chain "this pipeline can
		// produce a valid HDR composite for the postprocess pass".
		return GetTextureByName("hdr_composite") != nullptr;
	}

	void Pipeline::SortPassByIndex()
	{
		using DataPair = std::pair<unsigned int, std::string>;

		std::vector<DataPair> wrapper;
		wrapper.reserve(m_EntityManager->Count<Pass>());

		m_EntityManager->ForEach<Pass>([&](const Pass::Ptr &ptr) -> bool
		{
			wrapper.push_back(std::make_pair(ptr->GetRenderIndex(), ptr->GetName()));
			return true;
		});

		std::sort(wrapper.begin(), wrapper.end(), [](const DataPair &a, const DataPair &b)
		{
			return a.first < b.first;
		});

		m_SortedPasses.erase(m_SortedPasses.begin(), m_SortedPasses.end());
		m_SortedPasses.reserve(wrapper.size());
		for (auto pair : wrapper)
			m_SortedPasses.push_back(pair.second);
	}

	void Pipeline::ClearDebugCollidables()
	{
		m_DebugBoxBounds.clear();
		m_DebugFrustum.clear();
	}

	void Pipeline::AddDebugCollidable(const BoxBounds &bounds)
	{
		m_DebugBoxBounds.push_back(bounds);
	}

	void Pipeline::AddDebugCollidable(const Frustum &bounds)
	{
		m_DebugFrustum.push_back(bounds);
	}

	std::shared_ptr<Pass> Pipeline::GetPassByName(const std::string &name)
	{
		return m_EntityManager->Get<Pass>(name);
	}

	std::shared_ptr<Texture> Pipeline::GetTextureByName(const std::string &name) const
	{
		return m_EntityManager->Get<Texture>(name);
	}

	void Pipeline::ForEachPass(const std::function<bool(const std::shared_ptr<Pass> &)> &func)
	{
		m_EntityManager->ForEach<Pass>(func);
	}

	void Pipeline::ForEachTexture(const std::function<bool(const std::shared_ptr<Texture> &)> &func) const
	{
		m_EntityManager->ForEach<Texture>(func);
	}

	std::shared_ptr<Shader> Pipeline::GetShaderByName(const std::string &name)
	{
		return m_EntityManager->Get<Shader>(name);
	}

	std::shared_ptr<Texture> Pipeline::GetLastShadowTexture(const SceneNode &lightNode) const
	{
		auto it = m_LastShadowTextures.find(const_cast<SceneNode*>(&lightNode));
		if (it == m_LastShadowTextures.end())
			return nullptr;
		return it->second;
	}

	ShadowTileState Pipeline::GetLastShadowTileState(const SceneNode &lightNode) const
	{
		auto it = m_LastShadowTiles.find(const_cast<SceneNode*>(&lightNode));
		return it != m_LastShadowTiles.end() ? it->second : ShadowTileState();
	}

	ShadowTileRect Pipeline::GetLastShadowTileRect(const SceneNode &lightNode) const
	{
		return GetLastShadowTileState(lightNode).rect;
	}

	std::shared_ptr<SceneNode> Pipeline::GetCurrentCamera() const
	{
		return m_CurrentCamera;
	}

	void Pipeline::SetCurrentCamera(const std::shared_ptr<SceneNode> &ptr)
	{
		m_CurrentCamera = ptr;
	}

	void Pipeline::SetRenderTarget(RenderTarget* target)
	{
		m_RenderTarget = target;
	}

	RenderTarget* Pipeline::GetRenderTarget() const
	{
		return m_RenderTarget;
	}

	void Pipeline::SetDebugViewTexture(const std::shared_ptr<Texture> &ptr)
	{
		m_DebugViewTexture = ptr;
	}

	std::shared_ptr<Texture> Pipeline::GetDebugViewTexture() const
	{
		return m_DebugViewTexture;
	}

	void Pipeline::FilterNodes(const Collidable &collider, std::vector<std::shared_ptr<SceneNode>> &possibles, std::vector<std::shared_ptr<SceneNode>> &collisions)
	{
		collisions.erase(collisions.begin(), collisions.end());

		for (auto possible : possibles)
		{
			if (collider.IsInsideFast(possible->GetWorldAABB()))
				collisions.push_back(possible);
		}
	}

	Matrix4 Pipeline::GetCropMatrix(Matrix4 lightMatrix, Frustum frustum, std::vector<std::shared_ptr<SceneNode>> &casters)
	{
		// limit z
		auto corners = frustum.GetCurrentCorners();
		auto pos = lightMatrix.Multiply(corners[0]);
		float minZ = pos.z, maxZ = pos.z;
		for (auto corner : corners)
		{
			pos = lightMatrix.Multiply(corner);
			if (pos.z > maxZ) maxZ = pos.z;
			if (pos.z < minZ) minZ = pos.z;
		}

		for (auto caster : casters)
		{
			auto casterCorners = caster->GetWorldAABB().GetCorners();
			for (auto corner : casterCorners)
			{
				pos = lightMatrix.Multiply(corner);
				if (pos.z > maxZ) maxZ = pos.z;
			}
		}

		Matrix4 projMatrix;
		projMatrix.OrthoOffCenter(-1.0f, 1.0f, -1.0f, 1.0f, maxZ, minZ);
		projMatrix = Matrix4::DepthConvention(projMatrix);

		// limit xy
		float maxX = 0.0f, maxY = 0.0f;
		float minX = 0.0f, minY = 0.0f;

		auto mvp = projMatrix * lightMatrix;

		pos = mvp.Multiply(corners[0]);
		maxX = minX = pos.x / pos.w;
		maxY = minY = pos.y / pos.w;

		for (auto corner : corners)
		{
			pos = mvp.Multiply(corner);

			pos.x /= pos.w;
			pos.y /= pos.w;

			if (pos.x > maxX) maxX = pos.x;
			if (pos.x < minX) minX = pos.x;
			if (pos.y > maxY) maxY = pos.y;
			if (pos.y < minY) minY = pos.y;
		}

		// build crop matrix
		float scaleX = 2.0f / (maxX - minX);
		float scaleY = 2.0f / (maxY - minY);
		float offsetX = -0.5f * (maxX + minX) * scaleX;
		float offsetY = -0.5f * (maxY + minY) * scaleY;

		Matrix4 cropMatrix(
		{
			scaleX, 0.0f, 0.0f, 0.0f,
			0.0f, scaleY, 0.0f, 0.0f,
			0.0f, 0.0f, 1.0f, 0.0f,
			offsetX, offsetY, 0.0f, 1.0f
		});

		return projMatrix * cropMatrix;
	}

	namespace
	{
		// Depth-shader variant set for one shadow pass. Any variant may be
		// null (legacy pipeline JSONs lack them) -- Pick falls back to the
		// plain shader in that case.
		struct ShadowDepthShaders
		{
			std::shared_ptr<Shader> Plain;
			std::shared_ptr<Shader> Skin;
			std::shared_ptr<Shader> AlphaTest;
			std::shared_ptr<Shader> AlphaTestWind;
			std::shared_ptr<Shader> Wind;
			// INSTANCED variants for the active stream path (SSBO or
			// divisor resolved at fetch time).
			std::shared_ptr<Shader> Inst;
			std::shared_ptr<Shader> InstAlphaTest;
			std::shared_ptr<Shader> InstAlphaTestWind;
			std::shared_ptr<Shader> InstWind;

			std::shared_ptr<Shader> Pick(bool skinned, bool alphaTest, bool wind) const
			{
				if (skinned)
					return Skin ? Skin : Plain;
				std::shared_ptr<Shader> s;
				if (alphaTest && wind) s = AlphaTestWind;
				else if (alphaTest) s = AlphaTest;
				else if (wind) s = Wind;
				return s ? s : Plain;
			}

			// Null when no instanced variant exists -- the caller skips
			// instanced casters then (a non-instanced shader would draw
			// the whole batch at one transform).
			std::shared_ptr<Shader> PickInstanced(bool alphaTest, bool wind) const
			{
				std::shared_ptr<Shader> s;
				if (alphaTest && wind) s = InstAlphaTestWind;
				if (!s && alphaTest) s = InstAlphaTest;
				if (!s && wind) s = InstWind;
				if (!s) s = Inst;
				return s;
			}
		};

		void BindShadowWindUniforms(const std::shared_ptr<Shader> &shader,
			float engineTime, const Vector4 &windParams)
		{
			shader->BindFloat("u_time", engineTime);
			shader->BindFloat("u_wind_params", windParams.x, windParams.y, windParams.z, windParams.w);
		}

		// Draws one shadow caster with the shadow LOD policy and the
		// foliage depth variants. bindShader switches programs (and binds
		// pass-level uniforms like the light view matrix); bindProj binds
		// the projection for this draw (per cascade / cube face / single).
		// Tracks the last bound program so per-submesh shader switches
		// stay cheap. Returns the draw-call count.
		int DrawShadowCasterGeometry(
			const PacketCaster &caster,
			const ShadowDepthShaders &shaders,
			const std::function<void(const std::shared_ptr<Shader>&)> &bindShader,
			const std::function<void(const std::shared_ptr<Shader>&)> &bindProj,
			float engineTime, const Vector4 &windParams)
		{
			auto casterMesh = caster.mesh;   // shadow LOD picked at gather
			if (!casterMesh)
				return 0;

			// Match the legacy fallback: a skinned mesh without a skin
			// depth shader draws as static (bind pose at the node).
			const bool skinned = caster.skinned && shaders.Skin != nullptr;
			Matrix4 identityWorld;
			const unsigned int subCount = casterMesh->GetSubMeshCount();

			// Whole-mesh draw when nothing material-dependent splits the
			// draws: skinned meshes (no alpha test on skin in v1) and
			// submesh-less meshes.
			auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr;
			if (skinned || subCount == 0)
			{
				bool wind = false;
				if (!skinned && !caster.materials.empty() && caster.materials[0])
					wind = caster.materials[0]->GetWindEnabled();
				auto shader = shaders.Pick(skinned, false, wind);
				if (!shader)
					return 0;
				bindShader(shader);
				bindProj(shader);
				if (skinned)
					shader->BindMesh(casterMesh, caster.skinPalette.data(),
						static_cast<int>(caster.skinPalette.size()));
				else
					shader->BindMesh(casterMesh);
				shader->BindMatrix(Matrix4::WORLD_MATRIX, skinned ? identityWorld : caster.worldMatrix);
				if (wind)
					BindShadowWindUniforms(shader, engineTime, windParams);
				if (cmd)
					cmd->DrawIndexed(casterMesh->GetIndexCount());
				RenderUtil::Instance()->IncreaseTriangleCount(casterMesh->GetIndexCount());
				return 1;
			}

			// Per-submesh draws: MASK materials use the alpha-tested depth
			// variant with the diffuse texture bound (leaf-shaped shadows).
			int draws = 0;
			for (unsigned int sm = 0; sm < subCount; ++sm)
			{
				auto material = sm < caster.materials.size() ? caster.materials[sm] : nullptr;
				const bool alphaTest = material && material->GetAlphaMode() == AlphaMode::MASK &&
					material->GetTexture(Material::DIFFUSE_TEXTURE) != nullptr;
				const bool wind = material && material->GetWindEnabled();
				auto shader = shaders.Pick(false, alphaTest, wind);
				if (!shader)
					continue;
				bindShader(shader);
				bindProj(shader);
				shader->BindMesh(casterMesh);
				shader->BindMatrix(Matrix4::WORLD_MATRIX, caster.worldMatrix);
				if (alphaTest)
				{
					material->UpdateBuffer();
					shader->BindTexture(Material::DIFFUSE_TEXTURE, material->GetTexture(Material::DIFFUSE_TEXTURE));
					shader->BindFloat("u_alpha_cutoff", material->GetAlphaCutoff());
				}
				if (wind)
					BindShadowWindUniforms(shader, engineTime, windParams);
				shader->BindSubMesh(casterMesh, sm);
				auto subMesh = casterMesh->GetSubMeshAt(sm);
				if (cmd)
					cmd->DrawIndexed(subMesh->GetIndexCount(), subMesh->GetFirstIndex());
				RenderUtil::Instance()->IncreaseTriangleCount(subMesh->GetIndexCount());
				draws++;
			}
			return draws;
		}

		// Fetches the depth variants for one shadow pass. prefix is
		// "leagcy_depth" (dir/spot/CSM) or "cube_depth" (point). The
		// instanced variants resolve to the active stream path
		// (INSTANCE_SSBO on GL 4.3+, divisor attributes elsewhere).
		ShadowDepthShaders FetchShadowDepthShaders(Pipeline *pipeline, const char *prefix)
		{
			const bool ssbo = InstancedMeshStreamer::Get().UseSSBO();
			const std::string base(prefix);
			const std::string suffix = ssbo ? "_ssbo_shader" : "_shader";
			ShadowDepthShaders set;
			set.Plain = pipeline->GetShaderByName(base + "_shader");
			set.Skin = pipeline->GetShaderByName(base + "_skin_shader");
			set.AlphaTest = pipeline->GetShaderByName(base + "_alphatest_shader");
			set.AlphaTestWind = pipeline->GetShaderByName(base + "_alphatest_wind_shader");
			set.Wind = pipeline->GetShaderByName(base + "_wind_shader");
			set.Inst = pipeline->GetShaderByName(base + "_instanced" + suffix);
			set.InstAlphaTest = pipeline->GetShaderByName(base + "_alphatest_instanced" + suffix);
			set.InstAlphaTestWind = pipeline->GetShaderByName(base + "_alphatest_wind_instanced" + suffix);
			set.InstWind = pipeline->GetShaderByName(base + "_wind_instanced" + suffix);
			return set;
		}

		// Draws one instanced caster (ISM/HISM component) into the current
		// shadow map: all instances, deepest non-billboard LOD tier,
		// instanced draw per submesh. bindShader/bindProj match
		// DrawShadowCasterGeometry's contract.
		void DrawInstancedShadowCaster(
			const PacketInstanced &pk,
			const ShadowDepthShaders &shaders,
			const std::function<void(const std::shared_ptr<Shader>&)> &bindShader,
			const std::function<void(const std::shared_ptr<Shader>&)> &bindProj,
			float engineTime, const Vector4 &windParams)
		{
			auto baseMesh = pk.mesh;
			if (!baseMesh || !pk.caches)
				return;
			unsigned int tier = pk.shadowLodTier;
			if (!pk.residentLods.empty())
			{
				if (tier >= pk.residentLods.size() || pk.residentLods[tier] < 0)
					return;
				tier = static_cast<unsigned int>(pk.residentLods[tier]);
			}
			auto mesh = baseMesh->GetLodMesh(tier);
			if (!mesh || mesh->IsSkinnedMesh())
				return;
			const auto &matrices = pk.caches->worlds;
			if (matrices.empty())
				return;

			const unsigned int subCount = mesh->GetSubMeshCount();
			const unsigned int slots = subCount > 0 ? subCount : 1;
			for (unsigned int sm = 0; sm < slots; ++sm)
			{
				auto material = subCount > 0
					? (sm < pk.materials.size() ? pk.materials[sm] : nullptr)
					: (pk.materials.empty() ? nullptr : pk.materials[0]);
				const bool alphaTest = material && material->GetAlphaMode() == AlphaMode::MASK &&
					material->GetTexture(Material::DIFFUSE_TEXTURE) != nullptr;
				const bool wind = material && material->GetWindEnabled();
				auto shader = shaders.PickInstanced(alphaTest, wind);
				if (!shader)
					continue;
				bindShader(shader);
				bindProj(shader);
				if (alphaTest)
				{
					material->UpdateBuffer();
					shader->BindTexture(Material::DIFFUSE_TEXTURE, material->GetTexture(Material::DIFFUSE_TEXTURE));
					shader->BindFloat("u_alpha_cutoff", material->GetAlphaCutoff());
				}
				if (wind)
					BindShadowWindUniforms(shader, engineTime, windParams);
				InstancedMeshStreamer::Get().DrawInstanced(shader, mesh,
					subCount > 0 ? static_cast<int>(sm) : -1, matrices);
			}
		}

	}

	namespace
	{
		// Clip-NDC -> shadow-map uv/depth offset. GL clip z is [-1,1] and
		// needs the full *0.5+0.5 remap; [0,1] backends (Metal/D3D) keep z
		// as-is (x/y still remap).
		const Matrix4 &ShadowOffsetMatrix(const Matrix4 &glForm)
		{
			static const Matrix4 zeroToOne({
				0.5, 0.0, 0.0, 0.0,
				0.0, 0.5, 0.0, 0.0,
				0.0, 0.0, 1.0, 0.0,
				0.5, 0.5, 0.0, 1.0
			});
			return Matrix4::GetDepthZeroToOne() ? zeroToOne : glForm;
		}

		Matrix4 WidenShadowProjection(const Matrix4 &nominal, int sampledSize, int gutter)
		{
			const float scale = static_cast<float>(sampledSize) / (sampledSize + 2 * gutter);
			Matrix4 widen;
			widen.Raw[0] = scale;
			widen.Raw[5] = scale;
			return widen * nominal;
		}
	}

	std::pair<std::shared_ptr<Texture>, std::vector<Matrix4>> Pipeline::DrawCascadedShadowMap(FramePacket &packet, int lightIndex)
	{
		FURY_ZONE;
		const int numSplit = packet.csmSplitCount;
		auto &plight = packet.lights[lightIndex];

		// map size from the scene's render settings (default 1024)
		int csmSize = packet.csmMapSize;

		auto depth_buffer = Texture::GetTemporary(csmSize, csmSize, 4, TextureFormat::DEPTH24, TextureType::TEXTURE_2D_ARRAY);
		depth_buffer->SetBorderColor(Color::White);
		depth_buffer->SetWrapMode(WrapMode::CLAMP_TO_BORDER);

		const Matrix4 &lightMatrix = plight.lightMatrix;

		// draw casters to depth map, aka shadow map.
		{
			m_SharedPass->RemoveAllTextures();
			m_SharedPass->AddTexture(depth_buffer, false);

			m_SharedPass->SetBlendMode(BlendMode::REPLACE);
			m_SharedPass->SetClearMode(ClearMode::COLOR_DEPTH_STENCIL);
			m_SharedPass->SetClearColor(Color::White);
			m_SharedPass->SetCompareMode(CompareMode::LESS);
			m_SharedPass->SetCullMode(CullMode::BACK);

			m_SharedPass->Bind();

			if (auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr)
				cmd->SetDepthBias(1.0f, 1024.0f);

			// Foliage depth variants (alpha test / wind / instanced).
			// Missing entries fall back to the plain shaders.
			ShadowDepthShaders depthShaders = FetchShadowDepthShaders(this, "leagcy_depth");

			Shader* boundShader = nullptr;
			auto bindDepthShader = [&](const std::shared_ptr<Shader>& s) {
				if (!s || boundShader == s.get()) return;
				if (boundShader) boundShader->UnBind();
				s->Bind();
				s->BindMatrix(Matrix4::INVERT_VIEW_MATRIX, &lightMatrix.Raw[0]);
				boundShader = s.get();
			};

			// D3D12 and WebGPU clear only the bound slice when the pass begins.
			const auto backend = GRHIDevice ? GRHIDevice->GetBackend() : RHIBackend::OPENGL;
			const bool clearCascade = backend == RHIBackend::D3D12 || backend == RHIBackend::WEBGPU;
			for (int i = 0; i < numSplit; i++)
			{
				m_SharedPass->SetArrayTextureLayer(i);
				if (clearCascade)
					m_SharedPass->Clear(ClearMode::COLOR_DEPTH_STENCIL, Color::White);

				auto &casters = plight.csmCasters[i];
				for (auto &caster : casters)
				{
					// Instanced casters: one instanced draw per submesh at
					// the shadow LOD tier.
					if (caster.instancedIndex >= 0)
					{
						auto projI = plight.csmProj[i];
						DrawInstancedShadowCaster(packet.instanced[caster.instancedIndex], depthShaders, bindDepthShader,
							[&](const std::shared_ptr<Shader>& s) { s->BindMatrix(Matrix4::PROJECTION_MATRIX, &projI.Raw[0]); },
							packet.engineTime, packet.windParams);
						continue;
					}
					auto proj = plight.csmProj[i];
					int draws = DrawShadowCasterGeometry(caster, depthShaders, bindDepthShader,
						[&](const std::shared_ptr<Shader>& s) { s->BindMatrix(Matrix4::PROJECTION_MATRIX, &proj.Raw[0]); },
						packet.engineTime, packet.windParams);
					for (int d = 0; d < draws; d++) RenderUtil::Instance()->IncreaseDrawCall();
				}
			}

			if (auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr)
				cmd->SetDepthBias(0.0f, 0.0f);
			if (boundShader) boundShader->UnBind();

			m_SharedPass->UnBind();
		}

		std::vector<Matrix4> matrices;
		for (int i = 0; i < numSplit; i++)
			matrices.push_back(ShadowOffsetMatrix(m_OffsetMatrix) * plight.csmProj[i] * lightMatrix * packet.camera.worldMatrix);
		while (matrices.size() < 4) matrices.push_back(matrices.back());

		return std::make_pair(depth_buffer, matrices);
	}

	std::pair<std::shared_ptr<Texture>, Matrix4> Pipeline::DrawDirLightShadowMap(FramePacket &packet, int lightIndex)
	{
		FURY_ZONE;
		auto &plight = packet.lights[lightIndex];
		auto depth_buffer = Texture::GetTemporary(1024, 1024, 0, TextureFormat::DEPTH24, TextureType::TEXTURE_2D);
		depth_buffer->SetBorderColor(Color::White);
		depth_buffer->SetWrapMode(WrapMode::CLAMP_TO_BORDER);

		const Matrix4 &lightMatrix = plight.lightMatrix;
		const Matrix4 &projMatrix = plight.singleProj;

		// draw casters to depth map, aka shadow map.
		{
			m_SharedPass->RemoveAllTextures();
			m_SharedPass->AddTexture(depth_buffer, false);

			m_SharedPass->SetBlendMode(BlendMode::REPLACE);
			m_SharedPass->SetClearMode(ClearMode::COLOR_DEPTH_STENCIL);
			m_SharedPass->SetClearColor(Color::White);
			m_SharedPass->SetCompareMode(CompareMode::LESS);
			m_SharedPass->SetCullMode(CullMode::BACK);

			m_SharedPass->Bind();

			if (auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr)
				cmd->SetDepthBias(1.0f, 1024.0f);

			// Skinned casters use the skin depth shader (bone_matrices +
			// identity world_matrix) so their shadows deform; static
			// casters use the plain depth shader + caster world matrix.
			// Foliage variants (alpha test / wind / instanced) fall back
			// to plain when the pipeline JSON lacks them.
			Shader* boundShader = nullptr;
			ShadowDepthShaders depthShaders = FetchShadowDepthShaders(this, "leagcy_depth");
			auto bindDepthShader = [&](const std::shared_ptr<Shader>& s) {
				if (!s || boundShader == s.get()) return;
				if (boundShader) boundShader->UnBind();
				s->Bind();
				s->BindMatrix(Matrix4::INVERT_VIEW_MATRIX, &lightMatrix.Raw[0]);
				s->BindMatrix(Matrix4::PROJECTION_MATRIX, &projMatrix.Raw[0]);
				boundShader = s.get();
			};

			for (auto &caster : plight.casters)
			{
				// Instanced casters: one instanced draw per submesh at
				// the shadow LOD tier. The spot pass queries renderables
				// (not casters), so honor the flag here.
				if (caster.instancedIndex >= 0)
				{
					if (packet.instanced[caster.instancedIndex].castShadows)
						DrawInstancedShadowCaster(packet.instanced[caster.instancedIndex], depthShaders, bindDepthShader,
							[](const std::shared_ptr<Shader>&) {}, packet.engineTime, packet.windParams);
					continue;
				}
				int draws = DrawShadowCasterGeometry(caster, depthShaders, bindDepthShader,
					[](const std::shared_ptr<Shader>&) {}, packet.engineTime, packet.windParams);
				for (int d = 0; d < draws; d++) RenderUtil::Instance()->IncreaseDrawCall();
			}

			if (auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr)
				cmd->SetDepthBias(0.0f, 0.0f);
			if (boundShader) boundShader->UnBind();

			m_SharedPass->UnBind();
		}

		return std::make_pair(depth_buffer, ShadowOffsetMatrix(m_OffsetMatrix) * projMatrix * lightMatrix * packet.camera.worldMatrix);
	}

	std::pair<std::shared_ptr<Texture>, Matrix4> Pipeline::DrawPointLightShadowMap(FramePacket &packet, int lightIndex)
	{
		FURY_ZONE;
		auto &plight = packet.lights[lightIndex];
		auto depth_shader = GetShaderByName("cube_depth_shader");
		auto depth_buffer = Texture::GetTemporary(512, 512, 0, TextureFormat::DEPTH24, TextureType::TEXTURE_CUBE_MAP);

		const float radius = plight.effectiveRadius;
		const Vector4 lightPos = plight.worldPos;

		float aspect = (float)depth_buffer->GetWidth() / depth_buffer->GetHeight();
		Matrix4 projMatrix;
		projMatrix.PerspectiveFov(MathUtil::DegToRad * 90.0f, aspect, 1.0f, radius);
		projMatrix = Matrix4::DepthConvention(projMatrix);

		// draw casters to depth map, aka shadow map.
		{
			m_SharedPass->RemoveAllTextures();
			m_SharedPass->AddTexture(depth_buffer, false);

			m_SharedPass->SetBlendMode(BlendMode::REPLACE);
			m_SharedPass->SetClearMode(ClearMode::COLOR_DEPTH_STENCIL);
			m_SharedPass->SetClearColor(Color::White);
			m_SharedPass->SetCompareMode(CompareMode::LESS);
			m_SharedPass->SetCullMode(CullMode::BACK);

			m_SharedPass->Bind();

			depth_shader->Bind();
			depth_shader->BindMatrix(Matrix4::PROJECTION_MATRIX, &projMatrix.Raw[0]);
			depth_shader->BindFloat("light_far", radius);
			depth_shader->BindFloat("light_pos", lightPos.x, lightPos.y, lightPos.z);

			// Foliage depth variants (alpha test / wind / instanced);
			// missing JSON entries fall back to the plain shaders.
			ShadowDepthShaders depthShaders = FetchShadowDepthShaders(this, "cube_depth");

			Shader* boundShader = depth_shader.get();
			auto bindCubeShader = [&](const std::shared_ptr<Shader>& s) {
				if (!s || boundShader == s.get()) return;
				if (boundShader) boundShader->UnBind();
				s->Bind();
				s->BindMatrix(Matrix4::PROJECTION_MATRIX, &projMatrix.Raw[0]);
				s->BindFloat("light_far", radius);
				s->BindFloat("light_pos", lightPos.x, lightPos.y, lightPos.z);
				boundShader = s.get();
			};

			for (int i = 0; i < 6; i++)
			{
				// TODO: test if it's necessary to clear after attach new cubemap face.
				m_SharedPass->SetCubeTextureIndex(i);
				m_SharedPass->Clear(m_SharedPass->GetClearMode(), m_SharedPass->GetClearColor());

				for (auto &caster : plight.casters)
				{
					auto ivm = plight.cubeViews[i];

					// Instanced casters: one instanced draw per submesh.
					if (caster.instancedIndex >= 0)
					{
						if (packet.instanced[caster.instancedIndex].castShadows)
							DrawInstancedShadowCaster(packet.instanced[caster.instancedIndex], depthShaders, bindCubeShader,
								[&](const std::shared_ptr<Shader>& s) { s->BindMatrix(Matrix4::INVERT_VIEW_MATRIX, &ivm.Raw[0]); },
								packet.engineTime, packet.windParams);
						continue;
					}

					int draws = DrawShadowCasterGeometry(caster, depthShaders, bindCubeShader,
						[&](const std::shared_ptr<Shader>& s) { s->BindMatrix(Matrix4::INVERT_VIEW_MATRIX, &ivm.Raw[0]); },
						packet.engineTime, packet.windParams);
					for (int d = 0; d < draws; d++) RenderUtil::Instance()->IncreaseDrawCall();
				}
			}

			depth_shader->UnBind();

			m_SharedPass->UnBind();
		}

		return std::make_pair(depth_buffer, packet.camera.worldMatrix);
	}

	std::pair<std::shared_ptr<Texture>, Matrix4> Pipeline::DrawSpotLightShadowMap(FramePacket &packet, int lightIndex)
	{
		FURY_ZONE;
		auto &plight = packet.lights[lightIndex];
		auto depth_buffer = Texture::GetTemporary(1024, 1024, 0, TextureFormat::DEPTH24, TextureType::TEXTURE_2D);

		depth_buffer->SetBorderColor(Color::White);
		depth_buffer->SetWrapMode(WrapMode::CLAMP_TO_BORDER);

		const Matrix4 &lightMatrix = plight.lightMatrix;
		const Matrix4 &projMatrix = plight.singleProj;

		// draw casters to depth map, aka shadow map.
		{
			m_SharedPass->RemoveAllTextures();
			m_SharedPass->AddTexture(depth_buffer, false);

			m_SharedPass->SetBlendMode(BlendMode::REPLACE);
			m_SharedPass->SetClearMode(ClearMode::COLOR_DEPTH_STENCIL);
			m_SharedPass->SetClearColor(Color::White);
			m_SharedPass->SetCompareMode(CompareMode::LESS);
			m_SharedPass->SetCullMode(CullMode::BACK);

			m_SharedPass->Bind();

			if (auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr)
				cmd->SetDepthBias(1.0f, 1024.0f);

			// Skinned casters use the skin depth shader (bone_matrices +
			// identity world_matrix) so their shadows deform; static
			// casters use the plain depth shader + caster world matrix.
			// Foliage variants (alpha test / wind / instanced) fall back
			// to plain when the pipeline JSON lacks them.
			Shader* boundShader = nullptr;
			ShadowDepthShaders depthShaders = FetchShadowDepthShaders(this, "leagcy_depth");
			auto bindDepthShader = [&](const std::shared_ptr<Shader>& s) {
				if (!s || boundShader == s.get()) return;
				if (boundShader) boundShader->UnBind();
				s->Bind();
				s->BindMatrix(Matrix4::INVERT_VIEW_MATRIX, &lightMatrix.Raw[0]);
				s->BindMatrix(Matrix4::PROJECTION_MATRIX, &projMatrix.Raw[0]);
				boundShader = s.get();
			};

			for (auto &caster : plight.casters)
			{
				// Instanced casters: one instanced draw per submesh at
				// the shadow LOD tier. The spot pass queries renderables
				// (not casters), so honor the flag here.
				if (caster.instancedIndex >= 0)
				{
					if (packet.instanced[caster.instancedIndex].castShadows)
						DrawInstancedShadowCaster(packet.instanced[caster.instancedIndex], depthShaders, bindDepthShader,
							[](const std::shared_ptr<Shader>&) {}, packet.engineTime, packet.windParams);
					continue;
				}
				int draws = DrawShadowCasterGeometry(caster, depthShaders, bindDepthShader,
					[](const std::shared_ptr<Shader>&) {}, packet.engineTime, packet.windParams);
				for (int d = 0; d < draws; d++) RenderUtil::Instance()->IncreaseDrawCall();
			}

			if (auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr)
				cmd->SetDepthBias(0.0f, 0.0f);
			if (boundShader) boundShader->UnBind();

			m_SharedPass->UnBind();
		}

		return std::make_pair(depth_buffer, ShadowOffsetMatrix(m_OffsetMatrix) * projMatrix * lightMatrix * packet.camera.worldMatrix);
	}

	Matrix4 Pipeline::DrawPointLightShadowAtlasTile(FramePacket &packet, int lightIndex)
	{
		FURY_ZONE;
		auto &plight = packet.lights[lightIndex];
		if (!plight.shadowRefresh)
			return packet.camera.worldMatrix;
		auto depth_shader = GetShaderByName("cube_depth_shader");
		if (depth_shader == nullptr)
			return packet.camera.worldMatrix;
		auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr;
		if (cmd == nullptr)
			return packet.camera.worldMatrix;

		const float radius = plight.effectiveRadius;
		const Vector4 lightPos = plight.worldPos;
		const int faceSize = plight.shadowExpandedRect.width / 3 - 2 * ShadowTile::kGutter;
		Matrix4 projMatrix;
		projMatrix.PerspectiveFov(MathUtil::DegToRad * 90.0f, 1.0f, 1.0f, radius);
		projMatrix = Matrix4::DepthConvention(projMatrix);
		projMatrix = WidenShadowProjection(projMatrix, faceSize, ShadowTile::kGutter);

		cmd->SetDepthState(CompareMode::LESS, true, true);
		cmd->SetCullMode(CullMode::BACK);
		depth_shader->Bind();
		depth_shader->BindMatrix(Matrix4::PROJECTION_MATRIX, &projMatrix.Raw[0]);
		depth_shader->BindFloat("light_far", radius);
		depth_shader->BindFloat("light_pos", lightPos.x, lightPos.y, lightPos.z);
		ShadowDepthShaders depthShaders = FetchShadowDepthShaders(this, "cube_depth");
		Shader *boundShader = depth_shader.get();
		auto bindCubeShader = [&](const std::shared_ptr<Shader> &shader) {
			if (!shader || boundShader == shader.get())
				return;
			if (boundShader)
				boundShader->UnBind();
			shader->Bind();
			shader->BindMatrix(Matrix4::PROJECTION_MATRIX, &projMatrix.Raw[0]);
			shader->BindFloat("light_far", radius);
			shader->BindFloat("light_pos", lightPos.x, lightPos.y, lightPos.z);
			boundShader = shader.get();
		};

		for (int face = 0; face < 6; ++face)
		{
			const int pitch = faceSize + 2 * ShadowTile::kGutter;
			const int x = plight.shadowExpandedRect.x + (face % 3) * pitch;
			const int y = plight.shadowExpandedRect.y + (face / 3) * pitch;
			cmd->SetViewport(x, y, pitch, pitch);
			cmd->SetScissor(true, x, y, pitch, pitch);
			const auto &view = plight.cubeViews[face];
			for (auto &caster : plight.casters)
			{
				if (caster.instancedIndex >= 0)
				{
					if (packet.instanced[caster.instancedIndex].castShadows)
						DrawInstancedShadowCaster(packet.instanced[caster.instancedIndex], depthShaders, bindCubeShader,
							[&](const std::shared_ptr<Shader> &shader) {
								shader->BindMatrix(Matrix4::INVERT_VIEW_MATRIX, &view.Raw[0]);
							}, packet.engineTime, packet.windParams);
					continue;
				}
				int draws = DrawShadowCasterGeometry(caster, depthShaders, bindCubeShader,
					[&](const std::shared_ptr<Shader> &shader) {
						shader->BindMatrix(Matrix4::INVERT_VIEW_MATRIX, &view.Raw[0]);
					}, packet.engineTime, packet.windParams);
				for (int d = 0; d < draws; ++d)
					RenderUtil::Instance()->IncreaseDrawCall();
			}
		}
		if (boundShader)
			boundShader->UnBind();
		return packet.camera.worldMatrix;
	}

	Matrix4 Pipeline::DrawSpotLightShadowAtlasTile(FramePacket &packet, int lightIndex)
	{
		FURY_ZONE;
		auto &plight = packet.lights[lightIndex];
		const Matrix4 matrix = ShadowOffsetMatrix(m_OffsetMatrix) * plight.singleProj
			* plight.lightMatrix * packet.camera.worldMatrix;
		if (!plight.shadowRefresh)
			return matrix;
		auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr;
		if (cmd == nullptr)
			return matrix;

		const int size = plight.shadowRect.width;
		const Matrix4 projMatrix = WidenShadowProjection(plight.singleProj, size, ShadowTile::kGutter);
		cmd->SetViewport(plight.shadowExpandedRect.x, plight.shadowExpandedRect.y,
			plight.shadowExpandedRect.width, plight.shadowExpandedRect.height);
		cmd->SetScissor(true, plight.shadowExpandedRect.x, plight.shadowExpandedRect.y,
			plight.shadowExpandedRect.width, plight.shadowExpandedRect.height);
		cmd->SetDepthState(CompareMode::LESS, true, true);
		cmd->SetCullMode(CullMode::BACK);
		cmd->SetDepthBias(1.0f, 1024.0f);

		ShadowDepthShaders depthShaders = FetchShadowDepthShaders(this, "leagcy_depth");
		Shader *boundShader = nullptr;
		auto bindDepthShader = [&](const std::shared_ptr<Shader> &shader) {
			if (!shader || boundShader == shader.get())
				return;
			if (boundShader)
				boundShader->UnBind();
			shader->Bind();
			shader->BindMatrix(Matrix4::INVERT_VIEW_MATRIX, &plight.lightMatrix.Raw[0]);
			shader->BindMatrix(Matrix4::PROJECTION_MATRIX, &projMatrix.Raw[0]);
			boundShader = shader.get();
		};
		for (auto &caster : plight.casters)
		{
			if (caster.instancedIndex >= 0)
			{
				if (packet.instanced[caster.instancedIndex].castShadows)
					DrawInstancedShadowCaster(packet.instanced[caster.instancedIndex], depthShaders, bindDepthShader,
						[](const std::shared_ptr<Shader> &) {}, packet.engineTime, packet.windParams);
				continue;
			}
			int draws = DrawShadowCasterGeometry(caster, depthShaders, bindDepthShader,
				[](const std::shared_ptr<Shader> &) {}, packet.engineTime, packet.windParams);
			for (int d = 0; d < draws; ++d)
				RenderUtil::Instance()->IncreaseDrawCall();
		}
		cmd->SetDepthBias(0.0f, 0.0f);
		if (boundShader)
			boundShader->UnBind();
		return matrix;
	}

	void Pipeline::UpdateShadowTextureCache(
		const std::unordered_map<std::uint64_t, std::shared_ptr<Texture>> &byLightKey,
		const std::unordered_map<std::uint64_t, ShadowTileState> &tilesByLightKey)
	{
		// Per-frame map: a light that stopped casting shadows drops out
		// instead of leaving a stale pooled texture behind.
		m_LastShadowTextures.clear();
		for (const auto &kv : byLightKey)
			m_LastShadowTextures[reinterpret_cast<SceneNode *>(
				static_cast<uintptr_t>(kv.first))] = kv.second;
		m_LastShadowTiles.clear();
		for (const auto &kv : tilesByLightKey)
			m_LastShadowTiles[reinterpret_cast<SceneNode *>(
				static_cast<uintptr_t>(kv.first))] = kv.second;
	}

	void Pipeline::ExecutePacket(FramePacket &)
	{
		// Non-deferred pipelines have no packet path.
	}

	void Pipeline::DrawDebug(FramePacket &packet)
	{
		ASSERT_MSG(packet.camera.valid, "FramePacket.camera not valid!");

		auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr;
		if (cmd == nullptr)
			return;
		const bool hasDebugContent =
			packet.switches.test((size_t)PipelineSwitch::EDITOR_GRID) ||
			packet.switches.test((size_t)PipelineSwitch::MESH_BOUNDS) ||
			packet.switches.test((size_t)PipelineSwitch::CUSTOM_BOUNDS) ||
			packet.switches.test((size_t)PipelineSwitch::OCTREE_BOUNDS) ||
			packet.switches.test((size_t)PipelineSwitch::LIGHT_BOUNDS) ||
			!packet.debug.meshBounds.empty() || !packet.debug.customBoxes.empty() ||
			!packet.debug.customFrusta.empty() || !packet.debug.octreeBounds.empty() ||
			!packet.debug.buoyMarks.empty() || !packet.debug.probeOverlays.empty();
		if (!hasDebugContent)
			return;

		cmd->Clear(ClearMode::STENCIL_DEPTH, Color(0, 0, 0, 0));

		// Draw the grid first so the 3D overlays composite over it.
		DrawEditorGrid(packet);

		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::LESS, true, true, CullMode::BACK);

		auto meshBoundsOn = packet.switches.test((size_t)PipelineSwitch::MESH_BOUNDS);
		auto customBoundsOn = packet.switches.test((size_t)PipelineSwitch::CUSTOM_BOUNDS);
		auto lightBoundsOn = packet.switches.test((size_t)PipelineSwitch::LIGHT_BOUNDS);

		auto renderUtil = RenderUtil::Instance();
		RHITextureRef sceneDepth;
		if (!packet.switches.test(static_cast<size_t>(PipelineSwitch::DEBUG_XRAY)))
		{
			if (auto depth = GetTextureByName("gbuffer_depth"))
				sceneDepth = depth->GetRHITexture();
		}
		renderUtil->BeginDrawLines(packet.camera, sceneDepth);

		if (meshBoundsOn)
		{
			for (const auto &bounds : packet.debug.meshBounds)
				renderUtil->DrawBoxBounds(bounds, Color::White);
		}

		if (customBoundsOn)
		{
			for (const auto &bounds : packet.debug.customFrusta)
				renderUtil->DrawFrustum(bounds, Color::Green);

			for (const auto &bounds : packet.debug.customBoxes)
				renderUtil->DrawBoxBounds(bounds, Color::Green);
		}

		if (packet.switches.test((size_t)PipelineSwitch::OCTREE_BOUNDS))
		{
			// Depth palette mirrors OcTree::DrawDebugBounds.
			static const Color kPalette[6] = {
				Color::White, Color::Yellow, Color::Green,
				Color::Cyan, Color::Blue, Color::Magenta,
			};
			for (const auto &entry : packet.debug.octreeBounds)
				renderUtil->DrawBoxBounds(entry.first, kPalette[entry.second % 6]);
		}

		renderUtil->DrawProbeBricks(packet.debug.probeOverlays);

		// Buoyancy float-point markers, gathered into the packet when the
		// BUOYANCY_DEBUG switch is on.
		for (const auto &mark : packet.debug.buoyMarks)
		{
			const float r = mark.radius;
			const Vector4 &center = mark.center;
			float lines[18] = {
				center.x - r, center.y, center.z, center.x + r, center.y, center.z,
				center.x, center.y - r, center.z, center.x, center.y + r, center.z,
				center.x, center.y, center.z - r, center.x, center.y, center.z + r
			};
			renderUtil->DrawLines(lines, 18, mark.color, LineMode::LINES);
		}

		renderUtil->EndDrawLines();

		renderUtil->DrawProbeSpheres(packet.camera, packet.debug.probeOverlays, sceneDepth);

		renderUtil->BeginDrawMeshs(packet.camera, sceneDepth);

		if (lightBoundsOn)
		{
			for (const auto &light : packet.lights)
			{
				if (light.type == LightType::SPOT)
				{
					renderUtil->DrawMesh(light.volumeMesh, light.worldMatrix, light.color);
				}
				else if (light.type == LightType::POINT)
				{
					Matrix4 worldMatrix = light.worldMatrix;
					worldMatrix.AppendScale(Vector4(light.radius, 0.0f));
					renderUtil->DrawMesh(light.volumeMesh, worldMatrix, light.color);
				}
			}
		}

		renderUtil->EndDrawMeshes();

		cmd->SetDepthState(CompareMode::LESS, false, true);
	}

	void Pipeline::DrawEditorGrid(FramePacket &packet)
	{
		if (!packet.switches.test((size_t)PipelineSwitch::EDITOR_GRID))
			return;

		// Needs the deferred depth texture to occlude grid lines
		// behind geometry; pipelines without one skip the grid.
		auto depth = GetTextureByName("gbuffer_depth");
		if (!depth || !packet.camera.valid)
			return;

		static std::shared_ptr<Shader> gridShader;
		if (!gridShader)
		{
			// Screen-space reference grid on the XZ plane (engine
			// unit = 1 cm, so 100-unit minor / 1000-unit major
			// cells). The fragment reconstructs a world ray from the
			// inverse projection, intersects y=0, and emits a line
			// only where the plane point sits in front of the scene
			// depth (gbuffer stores -viewZ / camera_far).
			gridShader = Shader::Create("EditorGridShader", ShaderType::OTHER);
			if (!gridShader->Compile(EditorGridVsSource, EditorGridFsSource, ""))
			{
				FURYE << "Failed to compile editor grid shader!";
				gridShader = nullptr;
				return;
			}
		}

		auto *cmd = GRHIDevice ? GRHIDevice->GetCommandList() : nullptr;
		if (cmd == nullptr)
			return;

		auto quad = MeshUtil::GetUnitQuad();
		gridShader->Bind();
		gridShader->BindMesh(quad);
		gridShader->BindCameraData(packet.camera);
		gridShader->BindTexture("gbuffer_depth", depth);
		gridShader->BindInt("u_xray", packet.switches.test(static_cast<size_t>(PipelineSwitch::DEBUG_XRAY)));
		// NOTE: BindCamera's "invert_view_matrix" is the VIEW matrix
		// (world->view) in this engine's naming, not view->world -- the
		// world ray needs the camera's world matrix, bound explicitly.
		gridShader->BindMatrix("camera_world_matrix", packet.camera.worldMatrix);

		cmd->SetRasterState(BlendMode::ALPHA, CompareMode::LESS, false, false, CullMode::NONE);

		cmd->DrawIndexed(static_cast<unsigned int>(quad->Indices.Data.size()));

		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::LESS, true, true, CullMode::BACK);

		gridShader->UnBind();

		RenderUtil::Instance()->IncreaseDrawCall();
		RenderUtil::Instance()->IncreaseTriangleCount(static_cast<unsigned int>(quad->Indices.Data.size()));
	}
	// Palette order: LOD 0 = green, 1 = yellow, 2 = red, 3 = cyan,
	// 4 = magenta, 5 = white; deeper LODs wrap modulo the table size.
#if WITH_DBG_OVERLAY
	static const Color kLodColors[kLodPaletteSize] = {
		Color(0.0f, 1.0f, 0.0f, 1.0f),
		Color(1.0f, 1.0f, 0.0f, 1.0f),
		Color(1.0f, 0.0f, 0.0f, 1.0f),
		Color(0.0f, 1.0f, 1.0f, 1.0f),
		Color(1.0f, 0.0f, 1.0f, 1.0f),
		Color(1.0f, 1.0f, 1.0f, 1.0f)
	};

	Color GetLodDebugColor(unsigned int lodIndex)
	{
		return kLodColors[lodIndex % kLodPaletteSize];
	}
#endif
}
