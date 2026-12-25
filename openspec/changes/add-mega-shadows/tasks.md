# add-mega-shadows - tasks

Stop at task 1.4 if the tile-mapping, tile-clear, or gutter probe fails on any backend that is meant to run the atlas; do not begin atlas work behind an unproven viewport/scissor path.

## 1. Baseline and tile probes

- [x] 1.1 Capture a Tracy baseline of the city scene (default per-light path, clustered lighting requested, point shadows off) on the default backend and on Metal; record frame time, draw calls, and `GatherLights` / `ExecutePacket` / light-pass time in the design's Context
- [x] 1.2 Add an RHI probe that renders a known depth pattern into a tile at a known rect of a scratch depth texture through `SetViewport` + `SetScissor`, reads it back, and asserts texel row `y + t*h` and column `x + t*w` on each available backend; GATE: every backend must pass
- [x] 1.3 Add a probe that clears one tile to depth 1.0 with a depth-only full-viewport quad and asserts a neighbouring tile is unchanged on each available backend; GATE
- [x] 1.4 Add a probe that renders a caster across a tile's projection edge with the widened projection and a 2-texel gutter, then asserts an edge fetch reads caster depth and not the cleared default; GATE

## 2. Settings, budget, and dominant directional light (all backends)

- [x] 2.1 Add `r.shadow.maxPoint`, `r.shadow.maxSpot`, `r.shadow.dominantLight`, `r.shadow.mega`, `r.shadow.atlasSize`, `r.shadow.updateInterval` to `RenderSettings` and `ConsoleFeatures::AddRenderVariables` (group `shadow`, validators, defaults 4 / 4 / "" / 1 / 4096 / 8)
- [x] 2.2 Add the six rows to the Settings window Shadows section, writing the scene config and marking the scene dirty
- [x] 2.3 Implement game-thread ranking (clamped projected radius x intensity, sticky factor, node-key tie-break) and mark non-budgeted point and spot lights unshadowed in the packet; apply it in the per-light and clustered paths and in both storage modes
- [x] 2.4 In per-light mode render shadow maps only for budgeted lights and keep the clustered 6-slot fallback behaviour for budgets above 6
- [x] 2.5 Implement dominant directional selection (named light, else single shadow-casting light, else highest intensity with first-in-order tie-break), the once-per-state error for the ambiguous and unresolved cases, and mark the other directional lights unshadowed
- [x] 2.6 Add the Light inspector "Dominant Shadow Light" checkbox that reflects and writes `r.shadow.dominantLight` in the scene config
- [x] 2.7 Add a Lua guard for the settings round-trip, validator rejection, budget enforcement on the city (at most 4 point shadow maps), single-sun default, intensity fallback with one error, and explicit selection overriding intensity
- [x] 2.8 Verify per-light mode on OpenGL: city frame renders at most 4 point cube maps, and an image A/B at budget 16 against the 1.1 baseline stays within the render comparison tolerance

## 3. Cull distance for lights and mesh renderables

- [x] 3.1 Add `cull_distance` to `Light` and `MeshRender` (serialization, accessors, negative treated as 0, Lua `GetCullDistance` / `SetCullDistance`, inspector rows); leave `InstancedMeshRender` unchanged
- [x] 3.2 Pass the camera position through `SceneManager::GetRenderQuery` / `OcTree::GetRenderQuery` and skip mesh renderables by `GetWorldAABB().GetDistance(camera)` and local lights by `distance(camera, lightPos) - effectiveRadius`; directional lights ignore it; editor picking passes its camera
- [x] 3.3 Confirm shadow-caster queries have no distance test, and add a Lua guard: far mesh and far light are skipped, a culled building still casts into a nearby light's shadow, directional lights ignore the value, and the value round-trips
- [x] 3.4 A/B the city with default cull distances (0) against the 1.1 baseline image; it must be unchanged

## 4. Atlas storage: planning and render path

- [x] 4.1 Add the pipeline-owned atlas texture (`DEPTH24` 2D, `r.shadow.atlasSize`), created on the render thread, recreated on size change, cleared in full on creation
- [x] 4.2 Implement the game-thread tile planner (tiers, 2-texel gutter, shelf packing of expanded rects, stable rects per light key, degrade then repack then drop, release when a light leaves the budget) as a standalone class with a native unit test in `tests/native`
- [x] 4.3 Extend `PacketLight` and the frame shadow result with sampled rect, expanded rect, tier, and a refresh flag; keep all planning data in the packet so the render thread reads no scene state
- [x] 4.4 Implement atlas rendering: bind once with `ClearMode::NONE`, per tile `SetViewport` + `SetScissor` over the expanded rect, tile-clear depth draw, widened render projection, spot tile and point 3x2 face block through the existing depth shaders, widened spot caster query, no per-light temporaries in atlas mode
- [x] 4.5 Implement the refresh schedule (state and caster hash, skinned casters every frame, `r.shadow.updateInterval` with the per-frame interval cap) and resolve caster lists only for lights that refresh
- [x] 4.6 Verify tile isolation on Metal: two tiles, one refreshed, the other's readback unchanged including its gutter

## 5. Atlas storage: sampling

- [x] 5.1 Add tile-rect remap and gutter-clamped bilinear fetch to `ShadowCommon.glsl`, and atlas point (face selection) and spot shadow functions to `LocalLightCommon.glsl`
- [x] 5.2 Add atlas variants of the point and spot light shaders, their pipeline JSON entries, and the atlas + rect bindings in the per-light draw path
- [x] 5.3 Add the clustered atlas variant: one shadow sampler, tile rect in the cluster light record, spot matrix array by slot; remove the 6 + 6 shadow-count cap in atlas mode
- [x] 5.4 Update forward and particle shadow receive (`u_shadow_type` 1 and 4) to sample the atlas with the rect, and treat a casting light without a tile as unshadowed
- [x] 5.5 A/B the atlas against per-light maps at budget 16 on the city and on a spot-light scene on Metal and WebGPU; images must agree within the render comparison tolerance, with the face-seam difference documented

## 6. Editor surfaces

- [x] 6.1 Update the Profiler shadow section: tile-region preview and whole-atlas view in atlas mode, rect accessor through the frame result, `(no shadow map this frame)` for unbudgeted lights
- [x] 6.2 Show per-frame budget and atlas state in the Profiler: budgeted lights with tier and tile age, tiles refreshed, casting lights not budgeted

## 7. Verification and cleanup

- [x] 7.1 City on Metal, Vulkan, and WebGPU with default settings: at most 24 point-shadow face passes per frame, clustered lighting stays active with 9 shadowed point lights on compute-capable backends (WebGPU uses the per-light atlas fallback when compute/SSBO is unavailable), and frame time improves against the 1.1 baseline (set `r.clustered` inside `on_init` or the scene config; a console write before `Engine.run` is reset by `Scene::ApplyConfigLayers`)
- [x] 7.2 Run the city scenario and the planner unit test on the `build-asan` configuration
- [x] 7.3 Run `tests/render_baseline.py` city scenarios per backend; update baselines only where the default budget changes the image, and note why
- [x] 7.4 Confirm OpenGL stays on per-light mode with the budget applied and logs the mode once; record in the design what flipping the gate requires
- [x] 7.5 Update `docs/` and `tests/lua/README.md` where they describe local-light shadow behaviour and culling
- [x] 7.6 Fix dual-renderer nodes losing their aggregate instance AABB, deduplicate their shadow-caster entries, and verify the reported near-cascade palm shadow plus a focused regression
