# mesh-lod

## MODIFIED Requirements

### Requirement: The runtime SHALL pick the active LOD each frame from the camera's screen-coverage of the mesh's AABB

`MeshRender` SHALL cache a desired LOD and an `m_ActiveLod` (per-instance), updated by `UpdateActiveLod(cameraNode)` on each visible instance. The desired LOD is the **first** `i` walking `i = 0..count-1` such that `coverage >= Mesh::GetLodThreshold(i)`; when no threshold is met, the desired LOD is the deepest LOD (`count - 1`). `coverage` is the fraction of the viewport occupied by the mesh's AABB projected through the active camera, and it SHALL be computed from the mesh's **world-space** AABB - the owning `SceneNode`'s world transform (translation, rotation, scale) SHALL be applied to the model-space AABB before projection, so a mesh that is not at the world origin or not at unit scale still yields correct coverage. When the bound mesh has no chain (`GetLodCount() <= 1`), the desired LOD is always `0` and the bound mesh is drawn after its base is resident.

With streaming disabled or the desired LOD resident, `m_ActiveLod` SHALL equal the desired LOD. With streaming enabled and the desired LOD unavailable, `m_ActiveLod` SHALL identify the best valid resident fallback selected by the streaming service. Fallback selection SHALL prefer the desired LOD, then the nearest resident coarser LOD, then the finest resident base-capable LOD. It SHALL NOT rewrite the desired LOD, thresholds, or residency request. `GetActiveLod()` SHALL continue to report the LOD actually drawn, while a separate const accessor SHALL report the desired LOD for streaming diagnostics.

The previous comparison (`Mesh::GetLodThreshold(i) >= coverage`) was inverted: because `GetLodThreshold(0)` is fixed at `1.0` and `coverage` is clamped to `<= 1.0`, the first iteration was always true, pinning every mesh to LOD 0 regardless of camera distance. The corrected predicate is `coverage >= Mesh::GetLodThreshold(i)`.

#### Scenario: Active LOD follows screen-coverage

- **WHEN** a `MeshRender` references a mesh with chain thresholds `{1.0, 0.5, 0.1}`
- **AND** the camera's screen-coverage of the mesh is `0.6`
- **THEN** the desired LOD is `1` (`0.6 < 1.0` so LOD 0 is skipped; `0.6 >= 0.5` so LOD 1 is picked)
- **AND** `m_ActiveLod` is `1` when LOD 1 is resident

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
