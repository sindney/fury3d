#ifndef _FURY_MESH_H_
#define _FURY_MESH_H_

#include <vector>
#include <unordered_map>
#include <cstdint>
#include <optional>

#include "Fury/Entity.h"
#include "Fury/AssetStreamingManager.h"
#include "Fury/ArrayBuffers.h"
#include "Fury/BoxBounds.h"
#include "Fury/Buffer.h"
#include "Fury/ClusterLodAsset.h"
#include "Fury/Matrix4.h"
#include "Fury/MeshStreamPayload.h"

namespace fury
{
	class Material;
	class Mesh;
	struct StreamedRHIResourceGeneration;

	class FURY_API SubMesh final : public Buffer, public TypeComparable
	{
	public:

		friend class Shader;

		typedef std::shared_ptr<SubMesh> Ptr;

		static Ptr Create();

	protected:

		std::type_index m_TypeIndex;
		uint32_t m_StreamFirstIndex = 0;
		uint32_t m_StreamIndexCount = 0;
		std::weak_ptr<Mesh> m_Owner;

	public:

		ArrayBufferui Indices;

		SubMesh();

		~SubMesh();

		virtual void UpdateBuffer() override;

		virtual void DeleteBuffer() override;

		// if ur mesh is static, and won't change after import.
		// call this to free the memory allocated for vertex data.
		void DeleteRawData();

		virtual std::type_index GetTypeIndex() const override;

		void SetStreamRange(uint32_t first, uint32_t count) { m_StreamFirstIndex = first; m_StreamIndexCount = count; }
		uint32_t GetIndexCount() const { return m_StreamIndexCount == 0 ? (uint32_t)Indices.Data.size() : m_StreamIndexCount; }
		uint32_t GetFirstIndex() const { return m_StreamFirstIndex; }
		void SetOwner(const std::shared_ptr<Mesh>& owner) { m_Owner = owner; }
		std::shared_ptr<Mesh> GetOwner() const { return m_Owner.lock(); }
	};

	// Ordered chain of Mesh::Ptr LODs with per-LOD screen-coverage
	// transition thresholds. LOD 0 is the highest detail. Not an
	// Entity -- lives as a value type on MeshRender. Empty groups are
	// invalid and never assigned.
	class FURY_API LodGroup
	{
	public:

		LodGroup() = default;

		// Constructs a group from parallel arrays. The number of
		// meshes MUST equal the number of thresholds. Thresholds MUST
		// be in non-increasing order (LOD 0 >= LOD 1 >= ...); out-of-
		// order input is rejected with a FURYE and the group keeps its
		// default (empty) state.
		LodGroup(const std::vector<std::shared_ptr<class Mesh>> &meshes,
				 const std::vector<float> &thresholds);

		unsigned int GetLodCount() const;

		// Returns the mesh at LOD index `i`, or nullptr if out of range.
		std::shared_ptr<class Mesh> GetMesh(unsigned int i) const;

		// Returns the screen-coverage threshold at LOD index `i`, or
		// 0.0f if out of range.
		float GetThreshold(unsigned int i) const;

		bool IsEmpty() const;

		// Replaces the group's content. Validation: mesh and threshold
		// sizes MUST match and thresholds MUST be non-increasing. On
		// failure logs FURYE and the previous group state is preserved.
		void Set(const std::vector<std::shared_ptr<class Mesh>> &meshes,
				 const std::vector<float> &thresholds);

	private:

		std::vector<std::shared_ptr<class Mesh>> m_Meshes;

		std::vector<float> m_Thresholds;
	};

	class Joint;

	// TODO: Add read only property
	class FURY_API Mesh : public Entity, public Buffer,
						 public std::enable_shared_from_this<Mesh>
	{
	public:

		friend class Shader;

		typedef std::shared_ptr<Mesh> Ptr;

		static Ptr Create(const std::string &name);

	protected:

		BoxBounds m_AABB;

		std::vector<SubMesh::Ptr> m_SubMeshes;

		std::unordered_map<std::string, std::shared_ptr<Joint>> m_JointMap;

		std::vector<std::shared_ptr<Joint>> m_Joints;

		std::shared_ptr<Joint> m_RootJoint;

		bool m_CastShadows = false;

		// Additional LOD meshes (LOD 1..N). LOD 0 is this mesh itself.
		// Owned by this mesh and serialized inline -- they are not
		// registered as separate entities in the EntityManager.
		std::vector<std::shared_ptr<class Mesh>> m_LodMeshes;

		// Per-LOD screen-coverage threshold for LOD 1..N. Same length
		// as m_LodMeshes; non-increasing (LOD 1 >= LOD 2 >= ...).
		std::vector<float> m_LodThresholds;

		// Per-LOD billboard flag for LOD 1..N, parallel to m_LodMeshes
		// (LOD 0 is never a billboard). Empty means "no billboards".
		// A flagged tier is drawn via the billboard shader path and
		// skipped in shadow passes.
		std::vector<bool> m_LodBillboardFlags;

		// Material for the billboard tier. Billboard tiers live on the
		// mesh (not the renderer's per-submesh material slots, which are
		// keyed to LOD 0's submesh layout), so the tier's material travels
		// with the mesh. Serialized by name.
		std::weak_ptr<Material> m_BillboardMaterial;

		std::optional<ClusterLodDescriptor> m_ClusterLodDescriptor;

		std::shared_ptr<ClusterLodAsset> m_ClusterLodAsset;

		std::string m_StreamContentKey;
		AssetStreamRegistration m_StreamRegistration;
		uint32_t m_StreamDetail = 0;
		uint32_t m_StreamVertexLayout = 0;
		uint32_t m_StreamVertexCount = 0;
		uint32_t m_StreamIndexCount = 0;
		uint64_t m_StreamSourceContentHash = 0;
		bool m_StreamPinned = false;
		bool m_Streamed = false;
		bool m_StreamBaseReady = false;

	public:

		ArrayBufferf Positions;

		ArrayBufferf Normals;

		ArrayBufferf Tangents;

		ArrayBufferf UVs;

		ArrayBufferf Colors;

		ArrayBufferf Weights;

		ArrayBufferui IDs;

		ArrayBufferui Indices;

		Mesh(const std::string &name);

		virtual ~Mesh();

		void Serialize(Archive& ar) override;

		void AddSubMesh(const SubMesh::Ptr &subMesh);
		void ClearSubMeshes() { m_SubMeshes.clear(); }

		SubMesh::Ptr GetSubMeshAt(unsigned int index) const;

		unsigned int GetSubMeshCount() const;

		bool IsSkinnedMesh() const;

		std::shared_ptr<Joint> GetJoint(const std::string &name) const;

		std::shared_ptr<Joint> GetJointAt(unsigned int index) const;

		// this returns the count of joints that influences mesh's vertices.
		unsigned int GetJointCount() const;

		std::shared_ptr<Joint> GetRootJoint() const;

		// Replace this mesh's joint registry. Used by GltfImporter and any
		// other importer that needs to attach a freshly-built skeleton. The
		// rebuilt m_JointMap is keyed by joint name (matching what the
		// runtime mesh-load path expects).
		void SetJointTree(const std::vector<std::shared_ptr<Joint>> &joints,
			const std::shared_ptr<Joint> &root_joint);

		virtual void UpdateBuffer() override;

		virtual void DeleteBuffer() override;

		void CalculateAABB(const Vector4& min, const Vector4& max);

		// Reference bounds of the mesh's own geometry, in mesh space.
		void CalculateAABB();

		// Bounds of the currently posed skinned mesh, in world space.
		BoxBounds CalculateSkinnedWorldAABB() const;

		BoxBounds GetAABB() const;

		bool GetCastShadows() const;

		void SetCastShadows(bool state);

		// Canonical asset identity: the mesh's name is its path.
		std::string GetPath() const override { return m_Name; }

		// Path and name are the same string for meshes.
		void SetPath(const std::string &path) { m_Name = path; }

		const ClusterLodDescriptor *GetClusterLodDescriptor() const
		{
			return m_ClusterLodDescriptor ? &*m_ClusterLodDescriptor : nullptr;
		}
		void SetClusterLodDescriptor(const ClusterLodDescriptor &descriptor) { m_ClusterLodDescriptor = descriptor; }
		void ClearClusterLodDescriptor() { m_ClusterLodDescriptor.reset(); m_ClusterLodAsset.reset(); }
		const std::shared_ptr<ClusterLodAsset> &GetClusterLodAsset() const { return m_ClusterLodAsset; }
		void SetClusterLodAsset(const std::shared_ptr<ClusterLodAsset> &asset) { m_ClusterLodAsset = asset; }

		const std::string &GetStreamContentKey() const { return m_StreamContentKey; }
		bool IsStreamPinned() const { return m_StreamPinned; }
		void SetStreamPinned(bool pinned) { m_StreamPinned = pinned; }
		void ConvertStreamToPinned(bool preserveContentKey = false);
		void InitializeStreamMetadata(const AssetStreamRegistration& registration, uint32_t detail,
			uint32_t layout, uint32_t vertexCount, uint32_t indexCount, const std::array<float, 6>& bounds,
			const std::vector<MeshStreamSubmesh>& submeshes);
		void InitializeStreamLodChain(const std::vector<std::shared_ptr<Mesh>>& meshes,
			const std::vector<float>& thresholds, const std::vector<bool>& billboardFlags);
		void UpdateStreamResidency(const std::shared_ptr<const StreamedRHIResourceGeneration>& generation,
			bool resident, bool baseReady);
		bool IsStreamed() const { return m_Streamed; }
		bool IsStreamResident() const { return !m_Streamed || m_StreamBaseReady; }
		const AssetStreamRegistration& GetStreamRegistration() const { return m_StreamRegistration; }
		uint32_t GetStreamDetail() const { return m_StreamDetail; }
		uint32_t GetStreamVertexCount() const { return m_StreamVertexCount; }
		uint64_t GetStreamSourceContentHash() const { return m_StreamSourceContentHash; }
		uint32_t GetIndexCount() const { return m_StreamIndexCount == 0 ? (uint32_t)Indices.Data.size() : m_StreamIndexCount; }

		// LOD chain. LOD 0 is this mesh itself (highest detail). LODs
		// 1..N are additional Mesh objects owned by this mesh -- they
		// are saved inline with this mesh's JSON (not as separate
		// entities in the EntityManager) so a "loded mesh" is one
		// asset. Thresholds are screen-coverage values, one per
		// additional LOD, in non-increasing order (LOD 1's threshold
		// is the screen-coverage below which LOD 1 becomes the
		// active level).
		//
		// GetLodCount() returns 1 + m_LodMeshes.size() (the source
		// plus the additional levels). GetLodMesh(0) returns this
		// mesh; GetLodMesh(i) for i > 0 returns m_LodMeshes[i-1].
		// GetLodThreshold(0) is always 1.0 (LOD 0 is the highest
		// detail; it is active while the coverage stays above
		// GetLodThreshold(1)).
		unsigned int GetLodCount() const;
		std::shared_ptr<Mesh> GetLodMesh(unsigned int i) const;
		float GetLodThreshold(unsigned int i) const;
		// Read-only access to the full chain (LOD 1..N; LOD 0 is the
		// mesh itself and isn't in this list). Useful for the editor's
		// threshold editor.
		const std::vector<std::shared_ptr<Mesh>> &GetLodMeshes() const { return m_LodMeshes; }
		void SetLodMeshes(const std::vector<std::shared_ptr<Mesh>> &meshes,
						  const std::vector<float> &thresholds,
						  const std::vector<bool> &billboardFlags = {});
		// True if LOD tier i (0 = this mesh) is a billboard tier. Always
		// false for tier 0, out-of-range tiers, or when no flags are set.
		bool IsLodBillboard(unsigned int i) const;
		// Replaces the billboard flags on the existing chain. Flags must
		// be empty (clear) or match the LOD 1..N count; on mismatch logs
		// FURYE and the flags are unchanged.
		void SetLodBillboardFlags(const std::vector<bool> &flags);
		const std::vector<bool> &GetLodBillboardFlags() const { return m_LodBillboardFlags; }

		// The billboard tier's material (atlas texture). See
		// m_BillboardMaterial above. Resolved by name through the scene's
		// EntityManager at load.
		void SetBillboardMaterial(const std::shared_ptr<Material> &material);
		std::shared_ptr<Material> GetBillboardMaterial() const;
		void ClearLodChain();
	};

	// 64-bit FNV-1a fingerprint over every source vertex/index stream and submesh boundary.
	uint64_t FURY_API MeshContentHash(const class Mesh* mesh);

	// 16-character lowercase hexadecimal representation of a 64-bit
	// hash, e.g. 0x1a2b3c4d5e6f7a8b -> "1a2b3c4d5e6f7a8b". Used to
	// build the on-disk thumbnail filename `furye_<hex>.png`.
	std::string FURY_API FormatHashHex(uint64_t hash);
}

#endif // _FURY_MESH_H_