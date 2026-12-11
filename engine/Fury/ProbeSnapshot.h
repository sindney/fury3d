#ifndef _FURY_PROBE_SNAPSHOT_H_
#define _FURY_PROBE_SNAPSHOT_H_

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Fury/Color.h"
#include "Fury/EnumUtil.h"
#include "Fury/ProbeBVH.h"

namespace fury
{
	class Scene;

	constexpr std::uint32_t ProbeSnapshotVersion = 2;

	// Stale-tracking fingerprint categories. Geometry, Transforms,
	// Materials and Lights are computed from scene content during the
	// gather; Placement and Quality fingerprint bake settings and arrive
	// as caller inputs. Content folds all six together with the snapshot
	// version so any category change (or version bump) marks a bake stale.
	struct ProbeSnapshotFingerprints
	{
		std::uint64_t Geometry = 0;
		std::uint64_t Transforms = 0;
		std::uint64_t Materials = 0;
		std::uint64_t Lights = 0;
		std::uint64_t Placement = 0;
		std::uint64_t Quality = 0;
		std::uint64_t Content = 0;
	};

	struct ProbeTextureRecord
	{
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;
		std::uint32_t Channels = 0;
		WrapMode Wrap = WrapMode::REPEAT;
		Color Border = Color::Black;
		bool SRGB = false;
		std::vector<unsigned char> Pixels;
		std::uint64_t Hash = 0;
	};

	struct ProbeMaterialRecord
	{
		std::string Name;
		// diffuse_color * diffuse_factor (white when unset).
		Vector4 Diffuse = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
		// emissive_color * emissive_factor (black when unset).
		Vector4 Emissive = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
		std::shared_ptr<const ProbeTextureRecord> DiffuseTexture;
		std::uint64_t Hash = 0;
	};

	struct ProbeLightRecord
	{
		LightType Type = LightType::POINT;
		Color Tint = Color::White;
		float Intensity = 1.0f;
		Vector4 Position = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
		// World-space, normalized from the node's world matrix; the
		// light's default direction is (0,-1,0).
		Vector4 Direction = Vector4::NegYAxis;
		float InnerAngle = 0.0f;
		float OutterAngle = 0.0f;
		float Falloff = 0.0f;
		float Radius = 0.0f;
		float EffectiveRadius = 0.0f;
		bool CastShadows = false;
		std::uint64_t SourceID = 0;
		std::uint64_t Hash = 0;
	};

	// One gathered render source: a MeshRender, or an InstancedMeshRender
	// with all of its instances. Triangles [FirstTriangle, FirstTriangle +
	// TriangleCount) belong to it. SourceID packs the owner node's ordinal
	// in the deterministic preorder traversal of the whole scene tree into
	// the high 32 bits; per-triangle SourceIDs of instanced sources pack
	// instanceIndex + 1 into the low 32 bits (0 for MeshRender triangles).
	struct ProbeSourceRecord
	{
		std::uint64_t SourceID = 0;
		std::string NodeName;
		std::string MeshName;
		// Hash of the actual LOD0 payload read (positions, UVs, indices,
		// submesh ranges), not of any resident coarse tier.
		std::uint64_t GeometryHash = 0;
		std::uint32_t FirstTriangle = 0;
		std::uint32_t TriangleCount = 0;
		std::uint32_t InstanceCount = 1;
	};

	struct ProbeSnapshotSettings
	{
		std::uint64_t PlacementHash = 0;
		std::uint64_t QualityHash = 0;
	};

	// Immutable full-detail bake input. On any failure to obtain LOD0
	// geometry the gather stops, Error names the node and mesh, and the
	// partial result is invalid; resident coarse geometry is never used.
	struct ProbeSnapshot
	{
		std::vector<ProbeTriangle> Triangles;
		std::vector<ProbeMaterialRecord> Materials;
		std::vector<ProbeLightRecord> Lights;
		std::vector<ProbeSourceRecord> Sources;
		ProbeSnapshotFingerprints Fingerprints;
		Vector4 BoundsMin = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
		Vector4 BoundsMax = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
		std::string Error;

		explicit operator bool() const { return Error.empty(); }
	};

	// Deterministic whole-scene gather over the full node tree in preorder
	// child order. Includes opaque static MeshRender and InstancedMeshRender
	// geometry at LOD0 and every Light. Excludes editor-only, dynamic
	// BodySetup, Animator (animated), sky, ocean and particle subtrees, plus
	// skinned/weighted meshes, non-OPAQUE submeshes (MASK included) and
	// wind-enabled materials. Streamed meshes are read from their LOD0
	// stream payload (with one force full-detail flush when streaming is
	// active) without materializing streams or touching pool budgets.
	FURY_API Vector4 SampleProbeTexture(const ProbeTextureRecord &texture, float u, float v);
	FURY_API Vector4 SampleProbeDiffuse(const ProbeMaterialRecord &material, const ProbeTriangle &triangle,
		float u, float v);

	FURY_API ProbeSnapshot GatherProbeSnapshot(const Scene &scene, const ProbeSnapshotSettings &settings = {});
}

#endif // _FURY_PROBE_SNAPSHOT_H_
