# mesh-lod

## Purpose

LOD-aware mesh data model and runtime LOD selection. A `Mesh` may carry an inline LOD chain of additional `Mesh::Ptr` objects (LOD 1..N) alongside its own LOD-0 data. The runtime picks the active LOD each frame from the camera's screen-coverage of the mesh's AABB, and the editor exposes a "Generate LODs…" action that builds the chain via `meshopt_simplifySloppy`. Together these give artists a one-click way to produce production-grade LODs from any imported mesh without authoring `_LOD0`/`_LOD1`/`_LOD2` variants by hand.

## Requirements

### Requirement: `Mesh` SHALL own its LOD chain

`Mesh` SHALL hold an ordered list of additional LOD meshes (`m_LodMeshes`, type `std::vector<std::shared_ptr<Mesh>>`) and a parallel list of screen-coverage thresholds (`m_LodThresholds`, type `std::vector<float>`). LOD 0 is the source mesh itself; LODs 1..N are the additional entries in `m_LodMeshes`. `Mesh::GetLodCount()` returns `1 + m_LodMeshes.size()`. `Mesh::GetLodMesh(0)` returns the source mesh (`this`); `Mesh::GetLodMesh(i)` for `i > 0` returns `m_LodMeshes[i-1]`. `Mesh::GetLodThreshold(0)` returns `1.0`; `Mesh::GetLodThreshold(i)` for `i > 0` returns `m_LodThresholds[i-1]`. `m_LodMeshes` is owned by the mesh and serialized inline as a `lod_meshes` sub-object on the mesh's JSON; LOD meshes are NOT registered as separate entities in the scene's `EntityManager`. A `Mesh` with `m_LodMeshes.size() == 0` has no chain (single-mesh draw path).

#### Scenario: Mesh exposes its chain

- **WHEN** a mesh has 3 additional LOD meshes with thresholds `{0.5, 0.25, 0.0}` in `m_LodMeshes`
- **THEN** `GetLodCount()` returns `4`
- **AND** `GetLodMesh(0)` returns the mesh itself
- **AND** `GetLodMesh(1..3)` returns the 3 additional meshes in order
- **AND** `GetLodThreshold(0)` returns `1.0`
- **AND** `GetLodThreshold(1..3)` returns `0.5`, `0.25`, `0.0`

#### Scenario: Single-mesh path when chain is empty

- **WHEN** a mesh has `m_LodMeshes.size() == 0`
- **THEN** `GetLodCount()` returns `1`
- **AND** the renderer always draws the source mesh (`GetLodMesh(0)`)

### Requirement: `Mesh::SetLodMeshes` SHALL validate and apply a new chain

`Mesh::SetLodMeshes(meshes, thresholds)` SHALL validate that `meshes.size() == thresholds.size()` and that the thresholds are non-increasing (LOD 1 ≥ LOD 2 ≥ … ≥ LOD N); invalid input SHALL emit `FURYE` and leave the chain unchanged. On valid input, the chain is replaced.

#### Scenario: SetLodMeshes rejects out-of-order thresholds

- **WHEN** `SetLodMeshes` is called with 3 meshes and thresholds `{0.25, 0.5, 0.0}`
- **THEN** a `FURYE` log is emitted naming the out-of-order index
- **AND** `m_LodThresholds` is not modified

#### Scenario: SetLodMeshes replaces the chain

- **WHEN** `SetLodMeshes` is called with valid inputs
- **THEN** `m_LodMeshes` and `m_LodThresholds` are replaced with the new values
- **AND** `GetLodCount()` reflects the new chain length

### Requirement: The runtime SHALL pick the active LOD each frame from the camera's screen-coverage of the mesh's AABB

`MeshRender` SHALL cache a desired LOD and an `m_ActiveLod` (per-instance), updated by `UpdateActiveLod(cameraNode)` on each visible instance. `Mesh::GetLodThreshold(i)` (for `i > 0`) is the screen-coverage **below which** tier `i` activates: tier `0` owns `coverage >= threshold(1)`, tier `i` owns `threshold(i+1) <= coverage < threshold(i)`, and the deepest tier (`count - 1`) owns `coverage < threshold(count-1)`. The desired LOD is therefore the deepest tier index whose threshold the coverage still meets. `coverage` is the fraction of the viewport occupied by the mesh's AABB projected through the active camera, and it SHALL be computed from the mesh's **world-space** AABB - the owning `SceneNode`'s world transform (translation, rotation, scale) SHALL be applied to the model-space AABB before projection, so a mesh that is not at the world origin or not at unit scale still yields correct coverage. When the bound mesh has no chain (`GetLodCount() <= 1`), the desired LOD is always `0` and the bound mesh is drawn after its base is resident.

With streaming disabled or the desired LOD resident, `m_ActiveLod` SHALL equal the desired LOD. With streaming enabled and the desired LOD unavailable, `m_ActiveLod` SHALL identify the best valid resident fallback selected by the streaming service. Fallback selection SHALL prefer the desired LOD, then the nearest resident coarser LOD, then the finest resident base-capable LOD. It SHALL NOT rewrite the desired LOD, thresholds, or residency request. `GetActiveLod()` SHALL continue to report the LOD actually drawn, while a separate const accessor SHALL report the desired LOD for streaming diagnostics.

`GetLodThreshold(0)` is fixed at `1.0` and is not part of the selection walk: the walk starts at tier 1, so tier `0` is reachable whenever the coverage reaches `threshold(1)` - including thresholds above `1.0`, which an asset may author when the model is expected to fill more than the viewport before it drops to the next tier.

#### Scenario: Active LOD follows screen-coverage

- **WHEN** a `MeshRender` references a mesh with chain thresholds `{1.0, 0.5, 0.1}`
- **AND** the camera's screen-coverage of the mesh is `0.6`
- **THEN** the desired LOD is `1` (`0.6 < 1.0` so LOD 0 is skipped; `0.6 >= 0.5` so LOD 1 is picked)
- **AND** `m_ActiveLod` is `1` when LOD 1 is resident

#### Scenario: A threshold above one keeps tier 0 reachable

- **WHEN** a `MeshRender` references a mesh with chain thresholds `{1.5, 0.75, 0.4, 0.12}`
- **AND** the camera's screen-coverage of the mesh is `1.2`
- **THEN** the desired LOD is `1` (`1.2 < 1.5` so LOD 0 is skipped; `1.2 >= 0.75` so LOD 1 is picked)

#### Scenario: Active LOD is deepest when coverage is below the lowest threshold

- **WHEN** the camera starts close enough that coverage is `0.9` (`m_ActiveLod == 0`)
- **AND** the camera zooms out until coverage drops to `0.3`
- **THEN** the desired LOD changes from 0 to a deeper LOD across the zoom
- **AND** when that LOD is resident, the LOD-debug color and the drawn triangle count change accordingly

#### Scenario: Coverage uses the world-space AABB

- **WHEN** a mesh's owning node is translated far from the world origin and scaled to `0.5`
- **AND** the camera is positioned so the mesh's projected world-space AABB covers `0.2` of the viewport
- **THEN** `coverage` is computed from the world-transformed AABB, not the model-space AABB
- **AND** the desired and resident active LODs reflect that coverage

#### Scenario: No chain falls back to LOD 0

- **WHEN** the bound mesh has `GetLodCount() == 1`
- **THEN** the desired LOD is always `0`
- **AND** `m_ActiveLod` is `0` once its non-evictable base is resident

#### Scenario: Desired LOD is still streaming

- **WHEN** the desired LOD is 0 and only base LOD 2 is resident
- **THEN** `GetActiveLod()` returns 2 and the renderer draws LOD 2
- **AND** the desired-LOD accessor returns 0 until LOD 0 becomes resident

#### Scenario: Desired intermediate LOD has a coarser fallback

- **WHEN** the desired LOD is 1, LOD 1 is pending, and LODs 0 and 2 are resident
- **THEN** the renderer selects resident LOD 2 rather than the more expensive LOD 0
- **AND** the pending request for LOD 1 remains associated with the desired selection

#### Scenario: Base geometry is not ready

- **WHEN** an asynchronously loaded mesh has no resident LOD yet
- **THEN** its draw is skipped without substituting unrelated geometry or dereferencing an empty vertex array
- **AND** the first valid base generation is drawn after its ordered upload completes

### Requirement: `Mesh::Save` and `Mesh::Load` SHALL serialize and restore the LOD chain inline

`Mesh::Save` SHALL emit a `lod_meshes` array (full sub-Mesh JSON for each entry) and a parallel `lod_thresholds` float array when `m_LodMeshes` is non-empty. `Mesh::Load` SHALL read both arrays (optional — pre-LOD scene files don't have them); each entry in `lod_meshes` is loaded as a sub-Mesh and attached to the parent mesh's chain via `m_LodMeshes.push_back`. The chain survives a `FileUtil::SaveFile` → `FileUtil::LoadFile` round-trip.

#### Scenario: Round-trip a 3-LOD chain

- **WHEN** a mesh has `m_LodMeshes = [Tree_LOD1, Tree_LOD2]` and `m_LodThresholds = [0.5, 0.0]`
- **AND** the scene is saved then loaded
- **THEN** the loaded mesh has `GetLodCount() == 3`
- **AND** `GetLodMesh(1)->GetName() == "Tree_LOD1"`
- **AND** `GetLodThreshold(2) == 0.0`

#### Scenario: Load a pre-LOD mesh file

- **WHEN** `Load` reads a `Mesh` JSON that has no `lod_meshes` key
- **THEN** the mesh's `m_LodMeshes` is empty
- **AND** `GetLodCount() == 1`
- **AND** no error is logged

### Requirement: The engine SHALL provide `MeshSimplifier::SimplifyMesh` to generate an LOD chain from a source mesh

`MeshSimplifyOptions` SHALL configure `lod_count` (additional LODs beyond the source, clamped 1..5), `reduction_ratio` (per-level factor in (0,1); default `0.5`), and `target_error` (meshopt error tolerance; default `0.5` for sloppy-grid reduction). `SimplifyMesh(source, opts)` SHALL return a `MeshSimplifyResult` containing N generated meshes (LOD 1..N) and a parallel threshold array. The implementation SHALL use `meshopt_simplifySloppy` (aggressive, ignores borders) so meshes with many locked border vertices (typical of FBX/glTF UV-seamed assets) still reduce visibly. Per-submesh simplification is used so multi-submesh source meshes preserve their submesh structure.

#### Scenario: SimplifyMesh reduces triangles

- **WHEN** `SimplifyMesh` is called on a 10252-vert / 15189-tri mesh with `lod_count=3, reduction_ratio=0.5, target_error=0.5`
- **THEN** the result has 3 LOD meshes with strictly decreasing triangle counts
- **AND** LOD 1 has roughly half the source's triangles
- **AND** LOD 3 has roughly an eighth of the source's triangles
- **AND** the per-LOD thresholds are non-increasing (`1-ratio > 1-ratio² > ... > 0`)

#### Scenario: SimplifyMesh handles submeshes

- **WHEN** `SimplifyMesh` is called on a source with 3 submeshes
- **THEN** each generated LOD also has 3 submeshes
- **AND** the submesh count is preserved (1:1 with the source)

### Requirement: The editor SHALL provide a "Generate LODs…" action on the mesh editor window

The mesh editor SHALL include a `Generate LODs…` button (visible regardless of whether a chain already exists). Clicking it SHALL open a modal with `Total levels` (range 2..5), `Reduction ratio` (range 0.05..0.95, default 0.5), and `Target error` (range 0.001..1.0, default 0.5) inputs. On confirm, the editor calls `SimplifyMesh` and assigns the result to the source mesh via `Mesh::SetLodMeshes`. The chain is visible to all `MeshRender`s referencing the mesh immediately.

#### Scenario: Generate LODs creates a chain

- **WHEN** the user opens the mesh editor for a mesh with no chain
- **AND** clicks `Generate LODs…` with default settings
- **AND** confirms
- **THEN** the mesh's LOD chain has 3 entries
- **AND** the LOD dropdown in the metadata block lists `LOD 0..3`

### Requirement: `Mesh::GetLodCount` and `MeshRender::GetActiveLod` SHALL be stable per-frame accessors for editor debug reads

`Mesh::GetLodCount()` SHALL return the same value within a single frame's render pass (no mid-frame mutation). `MeshRender::GetActiveLod()` SHALL return the value most recently set by `UpdateActiveLod(cameraNode)` and SHALL remain valid for editor debug reads (e.g. histogram walks in the Profiler's LOD Debug section) until the next `UpdateActiveLod` call. Both accessors SHALL be `const`-qualified so editor code can read them without acquiring mutable ownership.

#### Scenario: LOD count is stable mid-frame

- **WHEN** the editor's Profiler reads `mesh->GetLodCount()` for a `MeshRender` mid-render
- **THEN** the returned value matches what `DrawUnit` saw when picking the active mesh

#### Scenario: Active LOD is readable from editor code

- **WHEN** the editor's LOD Debug section walks all `MeshRender`s in the scene and calls `render->GetActiveLod()` on each
- **THEN** the returned indices match the LODs actually drawn in the same frame

#### Scenario: Accessors are const

- **WHEN** the editor reads `mesh->GetLodCount()` and `render->GetActiveLod()` from a `const MeshRender*`
- **THEN** the calls compile and return the same value as the non-const overload

### Requirement: `Mesh` LOD tiers SHALL support a billboard flag

`Mesh` SHALL carry a parallel flag array (`m_LodBillboardFlags`, `std::vector<bool>`) of the same length as `m_LodMeshes`, exposed via `Mesh::IsLodBillboard(i)`. A flagged terminal tier is drawn via the `BILLBOARD` shader variant (a cylindrical camera-facing quad with atlas cell selection) instead of the tier's mesh geometry. The flag array is optional on serialization — a mesh with no chain has no flags; a chain with no flags array defaults to all-false. `Mesh::SetLodMeshes(meshes, thresholds, billboardFlags)` SHALL validate that `billboardFlags.size() == meshes.size()` when non-empty.

#### Scenario: Flagged terminal tier renders via BILLBOARD shader

- **WHEN** a mesh chain has 3 tiers and `IsLodBillboard(3)` is true
- **THEN** the renderer submits the mesh's `GetBillboardMaterial()` at the flagged tier
- **AND** the camera-facing quad uses the mesh's billboard atlas for the current view azimuth

#### Scenario: Flag/chain size mismatch rejected

- **WHEN** `SetLodMeshes(meshes, thresholds, billboardFlags)` is called with `meshes.size() == 3` and `billboardFlags.size() == 2`
- **THEN** a `FURYE` log is emitted
- **AND** the chain is not modified

### Requirement: Cluster LOD SHALL take precedence only for an active eligible cluster instance

When a `MeshRender` has a valid enabled cluster payload and the active camera/backend path supports cluster rendering, opaque GBuffer submission SHALL use the selected cluster cut instead of drawing a whole-mesh LOD tier. The existing `m_LodMeshes` chain and thresholds SHALL remain serialized and available for fallback. Cluster selection SHALL NOT rewrite the chain or convert it into a flat LOD sequence.

#### Scenario: Cluster mesh retains its legacy chain

- **WHEN** a mesh with both a whole-mesh LOD chain and valid cluster data renders through the cluster path
- **THEN** its opaque GBuffer geometry comes from selected clusters
- **AND** the existing LOD meshes, thresholds, and flags remain intact for fallback

### Requirement: Existing LOD rendering SHALL remain the compatibility path

Eligible static meshes SHALL load with valid mandatory cluster data even when cluster rendering is disabled. Skinned, transparent, billboard, vegetation-wind, unsupported material, or unsupported backend instances SHALL continue to use their existing whole-mesh LOD and rendering behavior. Disabling cluster rendering SHALL restore the previous LOD selection without requiring asset regeneration. Missing or invalid mandatory cluster data SHALL fail eligible asset loading rather than selecting a legacy missing-payload path.

#### Scenario: Disable cluster rendering at runtime

- **WHEN** a mesh with both LOD representations switches from cluster rendering to disabled or unsupported mode
- **THEN** the renderer draws the existing active whole-mesh LOD tier
- **AND** no cluster indirect draw for that instance remains in the frame

#### Scenario: Billboard tier is not replaced by clusters

- **WHEN** an existing mesh reaches a flagged billboard terminal tier or uses the billboard rendering path
- **THEN** that path remains outside initial cluster eligibility
- **AND** its billboard material and atlas behavior are unchanged

### Requirement: Legacy LOD debugging SHALL NOT misrepresent cluster selection

The existing whole-mesh `LOD_DEBUG_COLORS` overlay SHALL continue to describe legacy whole-mesh draws. Cluster draws SHALL use the dedicated cluster debug views and visible-record metadata rather than reporting `MeshRender::GetActiveLod()` as their selected geometric level.

#### Scenario: Both representations are visible in one viewport

- **WHEN** legacy LOD colors are enabled while one mesh uses clusters and another uses a whole-mesh LOD chain
- **THEN** the legacy mesh retains its existing LOD tint behavior
- **AND** the cluster mesh is inspected through `Cluster LOD` rather than a fabricated whole-mesh active-LOD index
