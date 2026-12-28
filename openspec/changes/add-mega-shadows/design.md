# add-mega-shadows - design

## Context

How shadows and culling work today (all facts probed in the current tree):

- **Gather (game thread).** `DeferredPipeline::GatherPacket` builds the light list from `SceneManager::GetRenderQuery(camera frustum)`, so lights are culled by frustum only, never by distance. For every shadow-casting light, `GatherLightShadowPlan` (`DeferredPipeline.cpp:530`) queries the octree and resolves a full caster list (meshes, materials, skin palettes, instanced indirections) into `PacketLight`.
- **Render (render thread).** `Pipeline.cpp:788-1094` has four shadow draws. Each allocates its own temporary texture and draws every caster: CSM is a `csmMapSize` 2D array, the single directional map is 1024 2D, a point light is a 512 cube (6 face passes, one clear each), a spot is 1024 2D. The per-light path draws one light volume per light; the clustered path calls `DrawLocalLightShadows` for all local shadow lights.
- **Clustered trap.** `EnsureClusterResources` (`DeferredPipeline.cpp:1138`) returns false when more than `ClusterGrid::MAX_POINT_SHADOWS` (6) point lights or 6 spot lights cast shadows, so `ResolveClusteredLighting` drops to the per-light path. The city has 9 shadowed point lights, so enabling clustering there falls back.
- **Directional lights.** Every shadow-casting directional light renders its own cascade set. There is no dominance rule and no setting for one.
- **Sampling.** `ShadowCommon.glsl` does manual `texelFetch` bilinear on `sampler2D` / `sampler2DArray`. Point lights use a hardware cube lookup against linear distance depth (`DrawDepthCube.glsl` writes `gl_FragDepth = length / light_far`). The clustered shader declares 6 cube samplers, 6 2D samplers, and 6 matrices with per-slot if-chains.
- **No distance culling.** The camera query tests only the frustum. `InstancedMeshRender` is the one component with a cull distance (`cull_distance`, 0 = off, tested per instance in `DeferredPipeline.cpp:122`). `BoxBounds::GetDistance(point)` already gives camera-to-box distance. `Light` and `MeshRender` have no such property.

Measured baseline of the city scene (Tracy, 1280x720, `MainCamera`, HDR on, render thread on, Apple M4 Pro; captures kept outside the repo in `/tmp/mega-shadows-baseline`):

| Config | Backend | Frame (median) | Draw calls | `GatherLights` | Light pass | Point shadow maps |
|---|---|---|---|---|---|---|
| default | OpenGL | 55.1 ms | 14 390 | 4.4 ms | 52.3 ms | 9, 50.4 ms |
| clustered requested | OpenGL | 55.7 ms | 14 390 | 4.4 ms | 53.0 ms | 9, 51.2 ms |
| point shadows off | OpenGL | 8.8 ms | 728 | 1.2 ms | 1.9 ms | none |
| default | Metal | 79.7 ms | 14 390 | 4.2 ms | 76.0 ms | 9, 73.7 ms |
| clustered requested | Metal | 80.4 ms | 14 390 | 4.2 ms | 76.7 ms | 9, 74.2 ms |
| clustered, 6 shadowed | Metal | 64.4 ms | 9 828 | 3.2 ms | 60.5 ms | 6, 57.9 ms (clustered effective) |
| point shadows off | Metal | 8.6 ms | 728 | 1.2 ms | 2.6 ms | none |

- The nine point lights are 92-93% of the frame and about 95% of draw calls, at roughly 253 caster draws per cube face. The 4 x 2048 cascades cost 1.8 ms.
- Image A/B on OpenGL (1280x720, `MainCamera`, HDR, frame 40) against a HEAD build of the same tree: at budget 16 the frame differs from HEAD by mean_abs_diff 0.008-0.03 and frac_gt_8 0.0001-0.0004, inside the same-binary rerun spread (HEAD 0.011 / 0.00015, budget build 0.023 / 0.00028). `max_abs_diff` is 63-71 for every pair, including two runs of the HEAD binary (68), so that criterion is not satisfiable on this host. The default budget of 4 changes the image (mean 2.98, frac 0.133): five of the nine street lights lose their shadows.
- On OpenGL, clustered lighting is unavailable regardless of light count: Apple GL 4.1 reports no SSBO and the pipeline skips `clustered_lighting_shader`. On Metal it falls back with 9 shadowed point lights because of the 6-shadow cap, and becomes effective at 6.
- These are CPU-zone times. Tracy GPU zones are absent on Apple GPUs, so the GPU share is unmeasured.

RHI facts that decide the approach:

- **There is no sub-rectangle texture aliasing on any backend.** `VkImageViewCreateInfo` carries only a mip range and an array-layer range; Metal's `newTextureViewWithPixelFormat:textureType:levels:slices:` carries levels and slices; WebGPU's `GPUTextureViewDescriptor` carries a mip range, a layer range, aspect, and format. None has an origin or size. The aliasing unit is the array layer (and mip level), not a rectangle inside a layer. The RHI has no texture-view type at all; render targets select a layer or cube face through `SetAttachmentLayer` / `SetAttachmentCubeFace`.
- **Viewport and scissor exist everywhere and agree on offscreen targets.** GL uses y-up rows; Vulkan offscreen uses a positive-height viewport on a y-down framebuffer; Metal offscreen uses a negative-height viewport; WebGPU compiles a `main_offscreen` vertex entry that negates clip Y (`WgslCompiler.cpp:144`). In all four, for viewport `(x, y, w, h)` a clip coordinate `t` in `[0,1]` lands on texel row `y + t*h`, and scissor `(x, y, w, h)` selects texel rows `y .. y+h-1`. The task 1.2 probe confirms this on OpenGL, Metal, Vulkan, and WebGPU.
- **The WebGPU runtime has no WGSL compiler.** `fury` looks up cooked WGSL and reflection in the DDC/pak, so GLSL created at runtime needs pre-generated WGSL, as `StartupSplashShader.h` does.
- **`RHICommandList::Clear` is whole-attachment on Vulkan, Metal, and WebGPU.** Only GL's `glClear` honours scissor. A tile therefore cannot be cleared through the RHI clear. GL's `glClear` also honours the write masks: a depth clear is a no-op while depth writes are disabled, so every full clear runs with the masks enabled.

How Unreal (the tree at `/Users/sindney/Documents/git/MorefunEngine`) handles draw distance, as a reference for D14:

- `UPrimitiveComponent::LDMaxDrawDistance` ("Desired Max Draw Distance") with `CachedMaxDrawDistance` ("Current Max Draw Distance"), where 0 means never cull by distance. The effective value is the smallest non-zero of the component's value and any `CullDistanceVolume` covering it. `ULightComponent::MaxDrawDistance` and `MaxDistanceFadeRange` both default to 0.
- The primitive test is per view and perspective-only: distance from the camera to the bounds centre against `MaxDrawDistance * r.ViewDistanceScale`, with a dithered fade band. Lights use `MaxDrawDistance * r.LightMaxDrawDistanceScale` with a fade to zero at the limit.
- The shadow depth pass has no draw-distance test (no references in `ShadowDepthRendering.cpp`), so a primitive culled from the main view can still cast shadows. A light past its limit fades out entirely and therefore casts nothing.

## Implementation evidence (2026-12-25)

- `tests/lua/shadow_atlas.lua` passes on Metal, Vulkan, and WebGPU: first render, cached tile age and skipped caster resolution, move-forced refresh, interval 0 and 2, budget 0, atlas recreation, and clustered activation where supported. Metal and Vulkan tile probes pass with no validation errors. The Metal city and planner also pass under ASAN.
- Atlas versus per-light at budget 16 and interval 0: the fair nine-light Metal city comparison has mean_abs_diff 0.0159 and frac_gt_8 0.000635; the controlled Metal spot comparison has 0.0486 and 0.00136, inside the Metal scenario's mean 1.0 and frac 0.004 tolerances (max 91). WebGPU city has mean_abs_diff about 0.011. The controlled WebGPU spot comparison has mean 0.0804 and frac 0.00274, with the residual localized to shadow-edge and face-filter texel sampling. The original WebGPU spot fixture also has deterministic per-light ground self-shadow acne (mean 0.6898, bit-identical across reruns) that the atlas does not exhibit; that is not treated as an atlas regression. As on the earlier baselines, isolated max_abs_diff spikes are not a usable criterion on this host.
- Default city performance: Metal drops from 79.7 ms / 14390 draws to 36.6 ms / 6804 draws. A same-build Vulkan A/B drops from 589 ms per-light to 251 ms atlas. The remaining Vulkan cost is dominated by per-draw `VulkanBuffer::Update` allocation (`vmaCreateBuffer`) in `FlushDrawState`, not atlas viewport, barrier, PSO, or GPU work; fixing that allocator is outside this change. Four point tiles refresh on the captured frames, so the 24-face cap holds. Metal clustered remains effective with nine casting point lights; WebGPU uses per-light atlas shading because compute/SSBO is unavailable.
- OpenGL and Metal `feature_hdr_off`, `feature_hdr_on`, and `feature_lambert` baselines were updated for the intentional default 4+4 budget; all six comparisons pass afterward. Budget 16 on OpenGL reproduces the old baseline exactly. WebGPU baseline runs show large whole-scene lighting differences that are not isolated to this change, so those baselines were not updated.

- A reported near-cascade palm-shadow cutoff was isolated to dual-renderer nodes, not CSM selection or atlas storage. `MeshRender` replaced the instance aggregate AABB with one tree's bounds, so cascade 0 rejected `PalmTreeGrove`; the octree also returned that node twice. Instanced bounds now take precedence, detaching restores the remaining renderer's bounds, and shadow queries return one instanced caster per node. `tests/lua/instanced_bounds.lua` passes, and the reported camera angle shows the full lower-right shadow on OpenGL and Metal.

## Goals / Non-Goals

**Goals:**

- Bound the per-frame cost of local-light shadows by a budget and a refresh schedule, independent of how many lights the scene has.
- Store all budgeted local-light shadows in one depth texture and bind one shadow sampler in the clustered shader.
- Size each light's region by its rank, with enough gutter that filtering never crosses into another tile or the cleared default.
- Use one mechanism on every backend, with OpenGL kept on the budget-only path by default.
- Have exactly one shadow-casting directional light, chosen by an explicit scene-level selection or by intensity.
- Let lights and mesh renderables drop out of the camera view by distance, with shadow casting unaffected.
- Keep the render thread free of scene access: the game thread decides tiles, the packet carries them.

**Non-Goals:**

- Virtual shadow maps, hardware comparison samplers, or a change to the CSM algorithm.
- Moving the directional cascades into the atlas.
- Per-face culling for point lights, dual-paraboloid point shadows, or cross-face filtering.
- Refresh throttling in the non-atlas path.
- Distance fade (Unreal's `MaxDistanceFadeRange`), global distance-scale console variables, cull distance volumes, or cull distance on particles, terrain, and ocean.
- Octree pruning by distance; the distance test is per object inside the existing walk.

## Decisions

### D1. One mechanism: viewport/scissor tiles plus shader-side remap

Each light's shadow region is a rectangle in one depth texture. It is rendered with `SetViewport` + `SetScissor` and sampled with `atlasUV = rect.xy + localUV * rect.zw`, with the bilinear footprint clamped to the tile's rendered rect. This is the only way to get sub-regions, because no backend can alias a sub-rectangle (Context). It is also the same code on all four backends, so there is no per-backend split to maintain.

Alternatives considered:

- **Layer-per-face 2D array (real aliasing, at layer granularity).** Each spot takes one layer and each point light six. Stable slots and per-layer clears are trivial, and `ShadowDepth2DArray` already exists. Rejected because tile size is fixed per array: rank-based sizing would need mip-level attachment views (GL's `SetAttachmentLayer` hardcodes level 0) and a full mip chain per layer, which is poor on memory, and the fixed layout wastes texels on low-rank lights.
- **Modern RHI aliasing, shader remap on GL.** Rejected because the "aliasing" half does not exist for sub-rects; the split would buy nothing.

### D2. Atlas layout: one `DEPTH24` 2D texture, power-of-two tiles with gutters

A single 2D depth texture of `r.shadow.atlasSize` (1024, 2048, or 4096; default 4096, about 64 MB at 4 bytes per texel, comparable to the default 4 x 2048 cascades). A spot light takes one square tile. A point light takes a 3x2 block of face tiles. Every tile carries a gutter of `G = 2` texels on each side (D13); the planner packs the expanded rect. Tiers, in sampled texels:

| Tier | Point face | Point block | Spot tile |
|------|-----------|-------------|-----------|
| 0    | 512       | 1536 x 1024 | 1024     |
| 1    | 256       | 768 x 512   | 512      |
| 2    | 128       | 384 x 256   | 256      |

The default budget (4 point + 4 spot) at tier 0 with gutters uses 10.6 M of 16.8 M texels at 4096. At smaller atlas sizes the allocator lowers tiers until the set fits.

### D3. Point lights become six perspective faces in a block

Faces keep the current basis (`kDirs` / `kUps` in `GatherLightShadowPlan`, which matches the GL cube convention) and the current linear distance depth, so `DrawDepthCube.glsl` is reused unchanged against 2D targets. Sampling replaces the cube lookup with face selection from the direction, a tile-local UV, and a clamped bilinear fetch, then the same `length(dir)` compare and bias as `LocalPointShadow`. Face tiles are not filtered across seams; this matches how slice-based point shadows behave in other engines and is accepted.

### D4. Tile sampling contract

Per shadowed light the shader gets a `vec4` tile rect in atlas UV (origin and size of the sampled tile) and, for spots, the existing view-to-shadow matrix. The shader maps tile-local UV into atlas UV and clamps the bilinear footprint to the tile's rendered rect, which is the sampled tile plus its gutter. UV or depth outside the sampled tile reads as lit. Sampling is manual `texelFetch`, so there is no border colour and no filtering bleed between tiles.

- **Per-light path:** `shadow_atlas` (2D) + `shadow_rect` uniforms replace `shadow_buffer` / `shadow_map` in the atlas shader variants.
- **Clustered path:** one `sampler2D u_shadow_atlas`; the rect travels in the light record (`ClusterLightUpload` gains one `vec4`); spot matrices stay a uniform array indexed by slot. The 6 cube + 6 2D samplers and the if-chains go away.
- **Forward and particle receive:** `u_shadow_type` 1 and 4 read the atlas with the rect.

### D5. Budget and ranking on the game thread

Candidates are shadow-casting point and spot lights that survived their cull distance (D14) and whose influence volume intersects the camera frustum. Score is projected influence radius in pixels, clamped to the viewport height, times intensity:

`score = min(radius / max(viewDepth, near) * viewportH / (2 tan(fov/2)), viewportH) * max(intensity, epsilon)`

A light that held a tile last frame gets a 1.25x sticky factor so borderline lights do not swap every frame. Lights sort by score (node key as tie-breaker); the top `r.shadow.maxPoint` and `r.shadow.maxSpot` are budgeted, the rest render unshadowed. Tier comes from the clamped pixel radius: at least 0.35 x viewport height is tier 0, at least 0.10 is tier 1, otherwise tier 2. The directional light is not ranked.

### D6. Stable tiles from a persistent allocator

A planner owned by the pipeline, touched only on the game thread, maps light node key to expanded tile rect, tier, last rendered frame, and a state hash. A budgeted light keeps its rect while it stays budgeted at the same tier; an upgrade to a larger tier is attempted only when the larger rect fits the free space, so a light that cannot be upgraded does not re-render every frame. New or re-tiered requests are placed by a shelf packer: each shelf opens at the tallest remaining tile and takes the subset of tiles that uses the most of the shelf's width, which pairs a point block with spot tiles in one shelf and fits the default budget at tier 0 in a 4096 atlas. When a request does not fit, the planner degrades the tiers of the tiles that were not placed, then repacks everything from scratch, then drops the lowest-ranked light. Tiles of lights that left the budget are reserved for a grace period of 3 frames (so a frame in flight can still finish sampling them) and are never sampled, because a light without a tile record renders unshadowed. The atlas texture itself is a pipeline member created on the render thread and recreated on size change, which invalidates every tile.

### D7. Refresh schedule

A tile is re-rendered when any of these holds:

1. It was just allocated or its tier changed.
2. The light's shadow state changed (world matrix, radius, cone angles).
3. The caster set changed (node keys, world matrices, mesh pointers, instanced cache versions), or it contains a skinned caster.
4. Its age reached `r.shadow.updateInterval` frames (default 8; 0 means every frame).

Forced refreshes (1-3) always run. Interval refreshes are limited to `ceil(tiles / interval)` per frame, highest score first, so a scene of static lights spreads its work. The game thread still runs the cheap octree query and hash for every budgeted light each frame, but resolves full caster lists only for lights that refresh. This is where most of the gather-side saving comes from. Spot change-detection queries use the widest tier-2 gutter as a conservative superset, so a later tier downgrade cannot leave a gutter caster out of the resolved list.

### D8. Tile clear is a depth-only draw over the expanded rect

The atlas is bound once per frame with `ClearMode::NONE` so cached tiles survive. Each refreshing tile is cleared to depth 1.0 by a full-viewport quad that outputs depth 1.0 under an `ALWAYS` depth test; the `LESS` test the casters use would reject 1.0 against stale depth and clear nothing. Viewport, scissor, and clear all cover the sampled tile plus its gutter. This works identically on all backends and avoids the whole-attachment RHI clear. A freshly created atlas is cleared once in full; GL's `glClear` honours the depth write mask, so that clear runs with depth writes enabled.

### D9. One shadow-casting directional light, selected at project level

The selection is a scene-level setting, `r.shadow.dominantLight`, holding one directional light's node name (empty means automatic). It lives in the scene's sibling config next to the other `r.shadow.*` variables, because it is a policy about the scene's lighting rather than a property of one light, and because a single field makes "only one light can be dominant" structural instead of a rule N component flags can break.

At gather, among directional lights with shadows enabled:

1. If the name is set and resolves to exactly one such light, that light is dominant.
2. If exactly one directional light casts shadows, it is dominant and nothing is logged. This covers the common single-sun scene.
3. Otherwise the highest-intensity shadow-casting directional light is dominant (ties go to the first in light order), and the renderer logs an error, once per distinct scene state, naming the winner, how many directional lights cast shadows, and the setting to set. If the name was set but does not resolve (node missing, not directional, shadows off, or two lights share the name), the error names that problem and the same fallback applies.

Every other directional light is marked non-casting for that frame. The dominant light renders CSM (or the single map) every frame and is never throttled or budgeted.

The Light inspector shows a "Dominant Shadow Light" checkbox that reflects the setting (checked when the setting names this node) and writes the scene config when toggled, so the choice is also available where the light is edited. The Settings window's Shadows section shows the name.

Rejected: a `shadow_dominant` flag on `Light`. It would need uniqueness enforced in code (clearing other flags on set, duplicate detection at load), it survives node duplication and scene merges as a silent conflict, and a stale flag is invisible from the scene level.

### D10. Storage modes and the OpenGL gate

- **Atlas mode** (`r.shadow.mega` = 1, on Vulkan, Metal, WebGPU by default): D2-D8 apply. The clustered shader uses the atlas variant on backends with the required compute/SSBO features. The current native WebGPU profile lacks those features and uses the per-light atlas shader instead; atlas storage does not imply clustered lighting.
- **Per-light mode** (OpenGL by default; any backend with `r.shadow.mega` = 0): the existing per-light cube and 2D maps, with the budget and dominance rules applied and every budgeted light rendered each frame. The clustered shader keeps its 6-slot arrays, so budgets above 6 disable clustering in this mode exactly as today. On OpenGL the per-light path is the only path, because clustered lighting is unavailable there (baseline: GL 4.1 reports no SSBO).

OpenGL uses the same viewport/scissor and remap mechanism, so enabling it later is a gate flip plus verification, not new code. The gate is a backend check in the pipeline, not an RHI capability, because nothing about the hardware is missing. Flipping it means adding `RHIBackend::OPENGL` to `atlasBackend` in `DeferredPipeline::GatherFrame`, then rerunning the tile probes, the atlas guard, and city/spot A/B with per-light deferred, forward, and particle receive. Clustered lighting remains unavailable on Apple GL 4.1 because it has no SSBO; the atlas does not change that gate.

### D11. Settings

New console variables in the `shadow` group, stored in `RenderSettings`, persisted through the scene config, and exposed in the Settings window's Shadows section:

| Variable | Type | Default | Range |
|----------|------|---------|-------|
| `r.shadow.maxPoint` | int | 4 | 0..16 |
| `r.shadow.maxSpot` | int | 4 | 0..16 |
| `r.shadow.dominantLight` | string | "" (automatic) | node name |
| `r.shadow.mega` | bool | 1 | |
| `r.shadow.atlasSize` | int | 4096 | 1024, 2048, 4096 |
| `r.shadow.updateInterval` | int | 8 | 0..64 frames |

### D12. Editor surfaces

The Profiler shadow section previews the selected light's tile region from the atlas (and offers a whole-atlas view), lists each budgeted light with tier and age, and shows `(no shadow map this frame)` for a casting light that is not budgeted. The Settings window gains the D11 rows, and the Light inspector gains the dominant-light checkbox from D9.

### D13. Every tile has a rendered gutter

A sampled tile's edge texels are the last texels of the light's projection, so a bilinear fetch at the edge reads one texel further. Without a gutter that texel is either a neighbouring tile's depth or the cleared default (1.0, lit), and both leak into the edge of the shadow. Each tile therefore reserves `G = 2` texels on every side, and the gutter is rendered, not left empty:

- The planner packs the expanded rect (tile + `2G` per axis), so neighbouring sampled tiles are at least `2G` texels apart and a tile on the atlas border keeps its gutter inside the atlas.
- The render viewport, scissor, and clear cover the expanded rect.
- The render projection is widened by `S / (S + 2G)` on x and y (S = tile edge), so the nominal frustum still lands exactly on the sampled tile while the gutter holds caster depth from a slightly larger frustum (about 0.8% wider at 512). The sampling matrix keeps the nominal projection.
- The bilinear footprint clamps to the expanded rect, not to the sampled tile. The "outside the tile reads as lit" test stays on the nominal `[0,1]` range.
- For point lights each face's widened field of view is about 90.9 degrees at 512, so adjacent faces overlap slightly in their gutters.
- The spot caster query uses the widened angle so casters that only reach into the gutter are still gathered.

`G = 2` covers the 2x2 bilinear footprint with one texel of margin for precision and for a wider kernel later. The cost is 4 texels per tile axis.

### D14. Cull distance for lights and mesh renderables

`Light` and `MeshRender` gain a `cull_distance` in centimetres. `InstancedMeshRender` keeps its existing property. The default is 0, which means never cull: this is Unreal's rule for `LDMaxDrawDistance` and `MaxDrawDistance`, it is the existing `InstancedMeshRender` convention, and any finite default would have to exceed every camera far plane to avoid changing existing scenes, which makes it the same as never culling. Negative values are treated as 0.

- **Mesh renderables (static and skinned).** Skipped in the camera query when `node->GetWorldAABB().GetDistance(cameraPos) > cull_distance`. Distance is measured to the nearest point of the world AABB, so a large merged mesh whose bounds reach the camera is not culled.
- **Local lights.** Skipped in the camera query when `distance(cameraPos, lightPos) - effectiveRadius > cull_distance`. A skipped light contributes no lighting and casts no shadow, and it never reaches ranking or budgeting. Directional lights ignore the property.
- **Where.** `SceneManager::GetRenderQuery` / `OcTree::GetRenderQuery` take the camera position and apply the test in the walk callback before a node is added. Editor picking passes its camera, so a culled object is not pickable.
- **Shadow casting is unaffected.** `GetVisibleShadowCasters` and `GetVisibleRenderables` are light-volume queries with no distance test, matching Unreal, where the shadow depth pass has no draw-distance test. A building culled from the view still shadows a nearby street light.
- **Surface.** Optional `cull_distance` in both components' serialization, inspector rows on Light and MeshRender, and Lua `GetCullDistance` / `SetCullDistance` on both.

## Risks / Trade-offs

- **Tile mapping could differ per backend in a way the code reading missed** -> Task 1.2 is a per-backend probe that renders a known pattern into a tile at a known rect and reads it back; nothing else starts until it passes.
- **Gutter leak if the widened projection is forgotten on one path** -> The probe covers a caster that crosses the tile edge and asserts the edge fetch reads caster depth, not the default.
- **Cached tiles show stale shadows for moving casters** -> Forced refresh on caster matrix, skin, and set changes; interval refresh bounds the rest. A light with skinned casters refreshes every frame.
- **Popping when lights trade budget slots or change tier** -> Sticky score, and a tier change is a forced re-render. No cross-fade in this change.
- **Lights outside the budget leak light through occluders** -> Documented behaviour; it is the same trade-off other engines make, and the budget is a setting.
- **Visible seams between point-light faces** -> Accepted; no cross-face filtering.
- **Atlas memory (64 MB at 4096)** -> 1024 and 2048 are supported; the allocator degrades tiers instead of failing.
- **Pointer-keyed planner entries can alias after a node is deleted** -> The state hash forces a refresh on mismatch, and entries expire.
- **Two shader variants per shadowed light shader (per-light and atlas)** -> More permutations at startup; the clustered shader loses twelve samplers in the atlas variant.
- **Wind-animated vegetation shadows update at the interval rate** -> Interval is configurable; 0 restores every-frame updates.
- **A dominant-light error on every ambiguous scene can be noisy** -> It is logged once per distinct scene state, not per frame, and only when more than one directional light casts shadows.
- **A cull distance set too low makes objects pop** -> Hard cull with no fade in this change; distance is measured to the nearest bounds point to reduce false culls on large meshes.

## Migration Plan

- Scenes without a config keep working: the budget defaults to 4 + 4, which changes the look of scenes with more shadow-casting local lights than that. Setting `r.shadow.maxPoint` / `r.shadow.maxSpot` to 16 restores near-old behaviour.
- `r.shadow.mega 0` returns to per-light maps with the budget still applied; it is the rollback for the atlas.
- Scenes with more than one shadow-casting directional light log one error on load until `r.shadow.dominantLight` is set; rendering continues with the intensity winner.
- The only serialization additions are the optional `cull_distance` fields; old scenes load with 0 (never cull).

## Open Questions

- Should tier thresholds and the sticky factor be console variables, or stay constants?
- Should the atlas be a 2D array so it can grow past 4096 in area?
- Per-face culling for point lights (skip faces outside the camera frustum) is a cheap follow-up once tiles are stable.
- Should particles, terrain chunks, and other renderables get a cull distance in a later change?
