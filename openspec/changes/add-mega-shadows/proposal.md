# add-mega-shadows

## Why

Every shadow-casting light in the camera frustum renders its own shadow map every frame, at any distance and with no cap. The city showcase has 9 shadowed point lights, so a frame renders 54 cube-face passes plus one 4-cascade sun map before any lighting happens. Enabling clustered lighting makes it worse: more than 6 shadowed point lights silently disables clustering and falls back to the per-light path. There is also no rule for multiple shadow-casting directional lights; each one gets its own full cascade set. Nothing can be culled by distance, so a light or mesh far outside any useful range costs the same as one next to the camera.

## What Changes

- Add a per-frame shadow budget for local lights: `r.shadow.maxPoint` and `r.shadow.maxSpot` (default 4 each). Lights outside the budget still light the scene, without shadows. The budget applies on every backend and in both the clustered and per-light lighting paths.
- Rank shadow-casting point and spot lights by projected screen size (with intensity as a tie-breaker and hysteresis so slots do not flicker). The main directional light's cascaded shadow map is never subject to the budget.
- Render all budgeted local-light shadows into one depth atlas: each spot light gets one tile, each point light a 3x2 block of face tiles. Tiles are sized by rank tier, rendered with viewport and scissor, and sampled with a shader-side UV remap. The atlas replaces the per-light cube and 2D shadow textures.
- Give every tile a gutter on all sides. The gutter is rendered with a slightly widened projection, so filtering at a tile edge reads real caster depth and never a neighbouring tile or the cleared default.
- Refresh tiles on a schedule instead of every frame: a tile is re-rendered when its light or caster set changes, or when it ages past an interval, under a per-frame refresh cap. Tiles keep their position while their light stays budgeted.
- Cast shadows from exactly one directional light per frame. A scene-level setting, `r.shadow.dominantLight`, names it by node name. When the setting is empty, the highest-intensity shadow-casting directional light wins and the renderer logs an error asking the user to select one. A scene with a single shadow-casting directional light uses it without complaint. The setting holds one name, so only one light can be selected.
- Add a cull distance to lights and to mesh renderables (static and skinned). A renderable farther than its cull distance from the camera is not drawn. A local light farther than its cull distance contributes nothing and casts no shadow. Shadow casters are not culled by the camera's distance. The default never culls.
- Keep OpenGL on the budget and dominance rules only. The atlas path is gated off there by default; it uses the same viewport/scissor and shader-remap mechanism as the other backends and can be enabled later.
- Update the editor: shadow previews show the atlas tile for each light, the Settings window exposes the new shadow settings, the Light inspector shows and sets the dominant light, and the profiler reports budgeted lights, tile sizes, and refresh counts.
- Not in this change: virtual shadow maps, moving the directional cascades into the atlas, per-face culling for point lights, dual-paraboloid point shadows, and distance fade.

## Capabilities

### New Capabilities

- `mega-shadow-atlas`: local-light shadow budget and ranking, the single-atlas tile allocator with gutters, atlas rendering and sampling, tile refresh policy, the dominant directional light rule, and the non-atlas fallback.
- `render-cull-distance`: per-component cull distance for lights and mesh renderables, applied to the camera view only.

### Modified Capabilities

- `clustered-deferred-lighting`: clustered shadow sampling reads the atlas instead of 6 cube and 6 2D samplers, and the shadow-count limit that disabled clustering is replaced by the budget.
- `shadow-debug-per-light`: per-light previews show the light's atlas tile, and lights without a tile report no shadow map this frame.
- `project-render-settings`: new `r.shadow.*` console variables in the scene config (budget, atlas tuning, dominant light) and their Settings window rows.
- `transparent-rendering`: point and spot shadow receive in the forward and particle paths sample the atlas, and only lights with a live tile are shadowed.
- `particle-system`: the dominant shadow source for an emitter is chosen among lights that have a live shadow tile this frame.

## Impact

- **Code**: `DeferredPipeline` (light gather, shadow plan, clustered and per-light lighting), `Pipeline` (shadow map draws, shadow result cache), `FramePacket` (per-light shadow records), `Light` and `MeshRender` (cull distance), `OcTree` camera query (distance test), `RenderSettings` and `ConsoleFeatures` (settings), editor Settings, Profiler, and Light inspector, and the city scenario.
- **Shaders**: `ShadowCommon.glsl`, `LocalLightCommon.glsl`, `PointLight.glsl`, `SpotLight.glsl`, `ClusteredLight.glsl`, `Forward.glsl`, the particle shader, and a depth-only tile-clear shader. Point-light sampling changes from a cube lookup to face selection plus a 2D tile fetch.
- **RHI**: no new device or command-list API. Offscreen viewport and scissor already exist on all four backends; a tile is cleared by a depth-only draw because the RHI clear is whole-attachment on Vulkan, Metal, and WebGPU.
- **APIs**: `Light` and `MeshRender` cull distance accessors with serialization, inspector rows, and Lua bindings; `InstancedMeshRender` keeps its existing cull distance; new `r.shadow.*` console variables.
- **Performance**: shadow passes per frame become bounded by the budget and the refresh cap. The city frame drops from 54 point-shadow face passes to at most 24, fewer when tiles are reused, and the clustered shader binds one shadow sampler instead of twelve. Cull distance removes far lights and meshes before any of that.
- **Verification**: existing city render scenarios on OpenGL, Metal, and WebGPU, a Tracy baseline of the city before the change, new atlas tile-mapping probes per backend, and an A/B against the per-light path.
