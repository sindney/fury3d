#include "Fury/EntityManager.h"
#include "Fury/AssetStreamingRuntime.h"
#include "Fury/Archive.h"
#include "Fury/Log.h"
#include "Fury/InstancedMeshRender.h"
#include "Fury/Mesh.h"
#include "Fury/MeshRender.h"
#include "Fury/Material.h"
#include "Fury/Scene.h"
#include "Fury/SceneNode.h"
#include "Fury/Joint.h"
#include "Fury/Camera.h"
#include "Fury/Engine.h"
#include "Fury/RenderThread.h"

#include <cmath>
#include <limits>
#include <cstdlib>
#include <string>

namespace fury
{
	MeshRender::Ptr MeshRender::Create(const std::shared_ptr<Material> &material, const std::shared_ptr<Mesh> &mesh)
	{
		return std::make_shared<MeshRender>(material, mesh);
	}

	MeshRender::MeshRender(const std::shared_ptr<Material> &material, const std::shared_ptr<Mesh> &mesh)
		: m_Mesh(mesh) 
	{
		m_TypeIndex = typeid(MeshRender);
		SetMaterial(material);
		SetMesh(mesh);
	};

	void MeshRender::Serialize(Archive& ar)
	{
		auto manager = ar.GetEntityManager();
		if (!manager && Scene::Active) manager = Scene::Manager();

		// Bound mesh; only omitted from a save when the reference died.
		std::string meshName;
		if (ar.IsSaving())
		{
			if (auto mesh = m_Mesh.lock())
				meshName = mesh->GetName();
		}
		ar << Conditional("mesh", meshName, !meshName.empty());
		if (ar.IsLoading())
		{
			if (!manager)
			{
				ar.SetError("active scene is null");
				return;
			}
			if (meshName.empty())
			{
				ar.SetError("mesh is missing");
				return;
			}
			auto mesh = manager->Get<Mesh>(meshName);
			if (!mesh)
			{
				ar.SetError("mesh " + meshName + " not found");
				return;
			}
			SetMesh(mesh);
			// Files predating cast_shadows keep the asset's flag.
			m_CastShadows = mesh->GetCastShadows();
		}

		ar.TransferNamed("cast_shadows", m_CastShadows,
			ArchiveFieldPolicy::Optional, true);
		ar.TransferNamed("cull_distance", m_CullDistance,
			ArchiveFieldPolicy::Optional, true);
		if (m_CullDistance < 0.0f) m_CullDistance = 0.0f;

		std::vector<std::string> materialNames;
		if (ar.IsSaving())
		{
			for (unsigned int i = 0; i < m_Materials.size(); i++)
			{
				if (auto material = m_Materials[i].lock())
					materialNames.push_back(material->GetName());
				else
					FURYW << "Found empty material pointer at " << i << "!";
			}
		}
		ar.Transfer("materials", materialNames, ArchiveFieldPolicy::Required, true);
		if (!ar.IsValid() || !ar.IsLoading()) return;
		if (!manager)
		{
			ar.SetError("active scene is null");
			return;
		}
		m_Materials.clear();
		for (const auto &name : materialNames)
		{
			if (name.empty())
			{
				ar.SetError("materials entry is empty");
				return;
			}
			auto material = manager->Get<Material>(name);
			if (!material)
			{
				ar.SetError("material " + name + " not found");
				return;
			}
			m_Materials.push_back(material);
		}
	}

	Component::Ptr MeshRender::Clone() const
	{
		auto clone = MeshRender::Create(nullptr, m_Mesh.lock());
		clone->m_CullDistance = m_CullDistance;
		unsigned int materialCount = static_cast<int>(m_Materials.size());

		for (unsigned int i = 0; i < materialCount; i++)
		{
			auto material = m_Materials[i];
			clone->SetMaterial(material.lock(), i);
		}

		return clone;
	}

	void MeshRender::SetMaterial(const std::shared_ptr<Material> &material, unsigned int index)
	{
		if (index < m_Materials.size())
			m_Materials[index] = material;
		else
			m_Materials.push_back(material);
	}

	std::shared_ptr<Material> MeshRender::GetMaterial(unsigned int index) const
	{
		if (index < m_Materials.size())
			return m_Materials[index].lock();
		else
			return nullptr;
	}

	unsigned int MeshRender::GetMaterialCount() const
	{
		return static_cast<int>(m_Materials.size());
	}

	void MeshRender::SetMesh(const std::shared_ptr<Mesh> &mesh)
	{
		m_Mesh = mesh;

		if (!m_Owner.expired())
			OnAttaching(m_Owner.lock());
	}

	std::shared_ptr<Mesh> MeshRender::GetMesh() const
	{
		return m_Mesh.lock();
	}

	bool MeshRender::GetRenderable() const
	{
		if (m_Mesh.expired())
			return false;

		for (auto material : m_Materials)
			if (material.expired())
				return false;

		if (m_Materials.size() < m_Mesh.lock()->GetSubMeshCount())
		{
			FURYW << "Material count and SubMesh count miss match!";
			return false;
		}

		return true;
	}

	bool MeshRender::GetCastShadows() const
	{
		return m_CastShadows;
	}

	void MeshRender::SetCastShadows(bool state)
	{
		m_CastShadows = state;
	}

	void MeshRender::OnAttaching(const std::shared_ptr<SceneNode> &node)
	{
		Component::OnAttaching(node);
		if (node->GetComponent<InstancedMeshRender>())
			return;
		auto mesh = m_Mesh.lock();
		if (!mesh)
			return;

		if (m_TransformSignalKey)
		{
			node->OnTransformChange->Disconnect(m_TransformSignalKey);
			m_TransformSignalKey = 0;
		}
		m_HasSkinnedBounds = false;

		if (!mesh->IsSkinnedMesh())
		{
			node->SetModelAABB(mesh->GetAABB());
			return;
		}

		// A skinned mesh's geometry is placed by the joint matrices, so
		// its bounds come from the pose. Fall back to the mesh's own
		// reference bounds until a pose has been applied.
		if (!UpdateSkinnedBounds())
			node->SetModelAABB(mesh->GetAABB());

		MeshRender::Ptr selfPtr = shared_from_this();
		m_TransformSignalKey = node->OnTransformChange->Connect(selfPtr, &MeshRender::OnOwnerTransformChanged);
	}

	void MeshRender::OnDetaching(const std::shared_ptr<SceneNode> &node)
	{
		Component::OnDetaching(node);
		if (m_TransformSignalKey)
		{
			node->OnTransformChange->Disconnect(m_TransformSignalKey);
			m_TransformSignalKey = 0;
		}
		m_HasSkinnedBounds = false;
		if (auto instanced = node->GetComponent<InstancedMeshRender>())
			instanced->RefreshOwnerAABB();
		else
			node->SetModelAABB(BoxBounds());
	}

	bool MeshRender::UpdateSkinnedBounds()
	{
		auto owner = m_Owner.lock();
		auto mesh = m_Mesh.lock();
		if (!owner || !mesh || !mesh->IsSkinnedMesh())
			return false;

		BoxBounds posed = mesh->CalculateSkinnedWorldAABB();
		Vector4 size = posed.GetSize();
		// A mesh with no skinned topology yields an empty box.
		if (!(size.x > 0.0f || size.y > 0.0f || size.z > 0.0f))
			return false;

		m_SkinnedWorldBounds = posed;
		m_HasSkinnedBounds = true;
		PublishSkinnedBounds();
		return true;
	}

	void MeshRender::PublishSkinnedBounds()
	{
		auto owner = m_Owner.lock();
		if (!owner || !m_HasSkinnedBounds)
			return;

		owner->SetModelAABB(owner->GetWorldMatrix().Inverse().Multiply(m_SkinnedWorldBounds));
	}

	void MeshRender::OnOwnerTransformChanged(const std::shared_ptr<SceneNode> &node)
	{
		// The node's transform does not move a skinned mesh's geometry,
		// so the published bounds stay put.
		PublishSkinnedBounds();
		node->UpdateOcTreeBounds();
	}

	unsigned int MeshRender::GetActiveLod() const
	{
		return m_ActiveLod;
	}

	std::shared_ptr<Mesh> MeshRender::GetActiveMesh() const
	{
		if (m_StreamBasePending)
			return nullptr;
		auto base = m_Mesh.lock();
		if (!base) return nullptr;
		const unsigned int count = base->GetLodCount();
		if (count <= 1) return base;
		if (m_ActiveLod >= count) return base->GetLodMesh(count - 1);
		return base->GetLodMesh(m_ActiveLod);
	}

	void MeshRender::UpdateActiveLod(const std::shared_ptr<SceneNode> &cameraNode)
	{
		m_StreamBasePending = false;
		auto base = m_Mesh.lock();
		if (!base)
		{
			m_DesiredLod = 0;
			m_ActiveLod = 0;
			return;
		}
		const unsigned int count = base->GetLodCount();
		auto owner = m_Owner.lock();
		BoxBounds aabb = (owner && !owner->GetWorldAABB().GetInfinite()) ? owner->GetWorldAABB() : base->GetAABB();
		float coverage = ComputeCoverageForBounds(aabb, cameraNode);
		if (owner && coverage >= 0.0f)
			coverage *= ComputeLodJitter(owner->GetWorldPosition());
		m_LastCoverage = coverage;
		m_DesiredLod = count <= 1 ? 0 : PickLodForCoverage(*base, coverage);
		AssetStreamingRuntime::RecordMeshDemand(base, m_DesiredLod, coverage, true,
			RenderThread::Get().CurrentFrameIndex(), Engine::GetTime());
		int selected = AssetStreamingRuntime::SelectMeshLod(base, m_DesiredLod);
		if (selected < 0)
		{
			m_StreamBasePending = true;
			m_ActiveLod = m_DesiredLod;
		}
		else
			m_ActiveLod = (unsigned int)selected;
	}

	float MeshRender::ComputeCoverageForBounds(const BoxBounds &worldAabb,
		const std::shared_ptr<SceneNode> &cameraNode)
	{
		if (!cameraNode)
			return -1.0f;
		auto camComp = cameraNode->GetComponent<Camera>();
		if (!camComp)
			return -1.0f;
		return ComputeCoverageForBounds(worldAabb, cameraNode->GetInvertWorldMatrix(),
			camComp->GetFov());
	}

	float MeshRender::ComputeCoverageForBounds(const BoxBounds &worldAabb,
		const Matrix4 &camInvWorld, float fov)
	{

		auto mn = worldAabb.GetMin();
		auto mx = worldAabb.GetMax();
		auto center = (mn + mx) * 0.5f;
		auto size = mx - mn;
		float radius = 0.5f * std::sqrt(size.x * size.x + size.y * size.y + size.z * size.z);
		if (radius < 1e-6f)
			return std::numeric_limits<float>::max();

		// View-space distance from the AABB center to the camera
		// origin. Combined with the perspective half-FOV tangent,
		// gives the fraction of the viewport the model's bounding
		// sphere fills vertically.
		auto centerView = camInvWorld.Multiply(center);
		float distance = std::fabs(centerView.z);
		if (distance < 1e-3f) distance = 1e-3f;

		float halfFovTan = std::tan(fov * 0.5f);
		if (halfFovTan < 1e-6f)
			return -1.0f;
		// Oversized projections retain coverage above one.
		float coverage = (radius / distance) / halfFovTan;
		return coverage;
	}

	unsigned int MeshRender::PickLodForCoverage(const Mesh &mesh, float coverage)
	{
		const unsigned int count = mesh.GetLodCount();
		if (count <= 1)
			return 0;
		if (coverage < 0.0f)
			return count - 1;

		// threshold(i) is the coverage below which tier i activates
		// (Mesh.h contract); tier 0 owns coverage >= threshold(1). Walk
		// deep->shallow: each tier whose threshold the coverage still
		// meets promotes the pick one slot shallower.
		unsigned int picked = count - 1;
		for (unsigned int i = count - 1; i >= 1; --i)
		{
			if (coverage >= mesh.GetLodThreshold(i))
				picked = i - 1;
		}
		return picked;
	}

	float MeshRender::ComputeLodJitter(const Vector4 &worldPos)
	{
		// Transition band, default +/-15%. FNV-1a over the cm-quantized
		// position keeps the jitter stable per object across frames while
		// decorrelating neighbors; moving an object re-seeds it.
		// FURY_LOD_JITTER overrides the band: 0 disables (A/B baseline),
		// any other float is the band fraction (e.g. 0.3 = +/-30%).
		static const float kBand = []()
		{
			const char *env = std::getenv("FURY_LOD_JITTER");
			if (env == nullptr)
				return 0.15f;
			float v = static_cast<float>(std::atof(env));
			return (v >= 0.0f && v < 0.95f) ? v : 0.15f;
		}();
		if (kBand <= 0.0f)
			return 1.0f;
		unsigned int h = 2166136261u;
		const int q[3] = {
			static_cast<int>(worldPos.x),
			static_cast<int>(worldPos.y),
			static_cast<int>(worldPos.z)
		};
		for (int c = 0; c < 3; ++c)
		{
			for (int b = 0; b < 4; ++b)
			{
				h ^= static_cast<unsigned int>((q[c] >> (b * 8)) & 0xff);
				h *= 16777619u;
			}
		}
		float h01 = static_cast<float>(h) / 4294967295.0f;
		return 1.0f + kBand * (2.0f * h01 - 1.0f);
	}
}