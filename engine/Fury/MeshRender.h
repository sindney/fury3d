#ifndef _FURY_MESHRENDER_H_
#define _FURY_MESHRENDER_H_

#include "Fury/BoxBounds.h"
#include "Fury/Component.h"

namespace fury
{
	class Material;

	class Mesh;

	class SceneNode;

	class Matrix4;

	class Vector4;

	class FURY_API MeshRender : public Component, public std::enable_shared_from_this<MeshRender>
	{
	public:

		typedef std::shared_ptr<MeshRender> Ptr;

		static Ptr Create(const std::shared_ptr<Material> &material, const std::shared_ptr<Mesh> &mesh);

	protected:

		std::vector<std::weak_ptr<Material>> m_Materials;

		// Per-instance shadow-casting flag. See GetCastShadows() below.
		bool m_CastShadows = true;

		// Camera cull distance in cm; 0 = never cull.
		float m_CullDistance = 0.0f;

		std::weak_ptr<Mesh> m_Mesh;

		// Cached active LOD index, updated by UpdateActiveLod() from
		// the camera's screen-coverage of the model's AABB. The LOD
		// chain itself lives on the bound Mesh (see Mesh::GetLodCount,
		// GetLodMesh, etc.) -- MeshRender only stores the per-instance
		// runtime selection.
		unsigned int m_ActiveLod = 0;
		unsigned int m_DesiredLod = 0;
		bool m_StreamBasePending = false;
		float m_LastCoverage = 0.0f;

		// Posed world-space bounds of a skinned mesh. A skinned mesh
		// renders with an identity model matrix, so its geometry follows
		// the joints and not the node; the node's world AABB is published
		// from this box and must not follow the node's transform.
		BoxBounds m_SkinnedWorldBounds;

		bool m_HasSkinnedBounds = false;

		// Key of the owning node's OnTransformChange subscription.
		size_t m_TransformSignalKey = 0;

	public:

		MeshRender(const std::shared_ptr<Material> &material, const std::shared_ptr<Mesh> &mesh);

		void Serialize(Archive& ar) override;

		Component::Ptr Clone() const override;

		void UpdateBuffer();

		// if index exceeds material.size().
		// it will append ur material to the end of the vector.
		void SetMaterial(const std::shared_ptr<Material> &material, unsigned int index = 0);

		std::shared_ptr<Material> GetMaterial(unsigned int index = 0) const;

		unsigned int GetMaterialCount() const;

		void SetMesh(const std::shared_ptr<Mesh> &mesh);

		std::shared_ptr<Mesh> GetMesh() const;

		bool GetRenderable() const;

		// Per-instance shadow-casting flag. Mesh is a shared resource
		// (multiple MeshRender instances can reference the same mesh),
		// so a flag on the mesh itself is shared across every tank
		// that uses it. Storing it on MeshRender makes "Cast Shadows"
		// genuinely per-instance -- toggling it on one tank leaves the
		// other tanks using the same mesh unaffected.
		bool GetCastShadows() const;

		void SetCastShadows(bool state);

		// Camera cull distance in cm; 0 = never cull, negative treated as 0.
		// Shadow casting is unaffected.
		float GetCullDistance() const { return m_CullDistance; }

		void SetCullDistance(float cm) { m_CullDistance = cm < 0.0f ? 0.0f : cm; }

		// Index of the mesh that should be drawn this frame. Updated
		// by UpdateActiveLod() at the top of the per-instance draw
		// path; defaults to 0 when the bound mesh has no LOD chain.
		unsigned int GetActiveLod() const;
		unsigned int GetDesiredLod() const { return m_DesiredLod; }
		float GetLastCoverage() const { return m_LastCoverage; }

		// Mesh::Ptr that should be drawn this frame. When the bound
		// mesh has a LOD chain (LodGroup), this returns the active
		// LOD; otherwise it returns the single bound mesh (or nullptr).
		std::shared_ptr<Mesh> GetActiveMesh() const;

		// Compute the active LOD from the camera's screen-coverage of
		// the bound mesh's AABB. Pick the highest i with
		// threshold[i] >= coverage. Call once per visible MeshRender
		// per frame; safe to call when no chain is bound (no-op).
		void UpdateActiveLod(const std::shared_ptr<SceneNode> &cameraNode);

		// Shared LOD coverage math (also used by InstancedMeshRender's
		// per-instance HISM bucketing). ComputeCoverageForBounds returns
		// the screen coverage of a world AABB for the camera, or a
		// negative value on degenerate input (camera missing / zero fov
		// -> caller picks the deepest LOD). PickLodForCoverage maps a
		// coverage value to a tier using the mesh's threshold chain:
		// threshold(i) is the coverage below which tier i activates, so
		// tier 0 owns coverage >= threshold(1).
		static float ComputeCoverageForBounds(const BoxBounds &worldAabb,
			const std::shared_ptr<SceneNode> &cameraNode);
		// Data-driven overload (render thread): same math from packet data.
		static float ComputeCoverageForBounds(const BoxBounds &worldAabb,
			const Matrix4 &camInvWorld, float fov);
		static unsigned int PickLodForCoverage(const Mesh &mesh, float coverage);

		// Dithered LOD transitions: stable per-object jitter of the
		// coverage value (hashed from a world position, quantized to cm)
		// so neighboring objects swap tiers at slightly different
		// distances instead of popping in lockstep. Returns a multiplier
		// in [1-band, 1+band]; apply to coverage before picking.
		static float ComputeLodJitter(const Vector4 &worldPos);

		// Recompute the posed world bounds of a skinned mesh and publish
		// them to the owning node. Returns false for a static mesh or a
		// mesh with no skinned topology.
		bool UpdateSkinnedBounds();

		friend class InstancedMeshRender;

	protected:

		virtual void OnAttaching(const std::shared_ptr<SceneNode> &node) override;

		virtual void OnDetaching(const std::shared_ptr<SceneNode> &node) override;

		// Push the cached posed bounds onto the owning node.
		void PublishSkinnedBounds();

		void OnOwnerTransformChanged(const std::shared_ptr<SceneNode> &node);
	};
}

#endif // _FURY_MESHRENDER_H_