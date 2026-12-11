## Context

The engine has HDR PBR direct lighting, shadows, a procedural atmosphere, and three RHI backends, but no spherical-harmonic utilities, light probes, baked GI format, or general CPU ray-tracing facility. The current HDR ambient term is the constant `albedo * u_ambient` in `PbrCombine.glsl`; the LDR pipeline has a separate constant ambient path. This change adds baked spatial diffuse GI without replacing direct lighting, reflection handling, or the LDR pipeline.

The relevant integration points are:

- `AdaptiveProbeVolume` follows the component/archive patterns in `SceneNode.cpp` and the path-backed baked-asset pattern used by `OceanComponent`/`OceanWaves`.
- Ordinary, indirect-cluster, and visibility-resolved geometry all produce the same view-space normal and linear-depth GBuffer contract. Probe lighting can therefore be a deferred screen-space pass rather than another geometry or visibility path.
- `DeferredLightingPBR.json` currently runs direct light accumulation, PBR combine, sky, and downstream passes. A probe target can be inserted between direct lighting and combine without changing transparent or postprocess ordering.
- `SkyAtmosphere` already generates its sky-view LUT on the render thread. That LUT contains atmosphere radiance and a ground-bounce approximation, while sun/moon discs and clouds are added downstream. It is a suitable source for ambient SH without duplicating direct discs or specialized cloud lighting.
- The engine uses centimetres: 1 world unit is 1 cm. Probe spacing defaults use 100, 300, and 900 world units to correspond to Unity's 1, 3, and 9 m levels. Serialized positions and shader world reconstruction remain in engine units.
- The RHI supports 2D/3D floating-point textures and fragment rendering on OpenGL, Metal, and Vulkan. It has no general bindless sampler heap. Runtime sampling therefore uses a fixed set of bound textures and one draw per containing volume rather than dynamic sampler indexing.
- Full-detail mesh/texture residency is no longer guaranteed. Baking is an immediate consumer and must explicitly force and flush required source assets before taking its snapshot. Runtime probe textures have independent immutable RHI generations and do not enter the ordinary KTX2 texture streamer.
- The canonical Sponza scene is `examples/Projects/samples/sponza/Sponza.bin`: about 262k triangles and 103 submeshes, with saved LDR settings and no useful saved camera. The GI sample must explicitly configure HDR PBR, lighting, cameras, and probe settings. Its submesh count also means Sponza is not a dependable visibility-buffer activation fixture.

The Unity documentation establishes the brick model, adaptive placement, eight-probe per-pixel sampling, and sky-occlusion workflow. Robert Cupisz's interpolation talk supplies useful invariants: exactness at probes, local monotone weights, partition of unity, continuity, and careful handling of invalid probes and extrapolation. Its Delaunay tetrahedralization is not Unity's current APV runtime and is not needed for the nested brick design.

## Goals / Non-Goals

**Goals:**

- Automatically place deterministic 4x4x4-probe bricks at nested factor-of-three spacings from full-detail static geometry.
- Bake RGB L2 diffuse indirect radiance and separate scalar L2 directional sky visibility on the CPU, with deterministic output, cancellation, and no graphics context.
- Reduce wall leaks and subdivision seams through validity, dilation, normal-offset retries, validity-aware interpolation, and coarse-to-fine boundary initialization.
- Sample baked diffuse GI per pixel for static and dynamic opaque deferred receivers on OpenGL, Metal, and Vulkan.
- Relight sky visibility from the current atmosphere ambient SH without rebaking, while clearly limiting this update to sky-derived diffuse light.
- Provide editor and headless bake workflows, diagnostics, safe stale/missing-data behavior, cook/pak support, and a reproducible Sponza sample.
- Preserve current rendering and dependencies for scenes without a valid enabled probe volume.

**Non-Goals:**

- Real-time path tracing, real-time rebaking, dynamic-geometry bounce lighting, or moving baked volumes with receivers.
- Specular/reflection probes, general image-based lighting, lightmaps, or changing the ocean/cloud/particle/custom forward lighting models.
- Probe-brick streaming, open-world sparse pages, lighting scenarios, scenario blending, or cross-volume blending.
- Delaunay tetrahedralization, GPU baking, hardware ray tracing, Embree, or another third-party dependency.
- Individual probe position editing, manual probe clouds, forward transparent GI, or changes to the LDR Lambert pipeline.
- A claim that sky occlusion updates baked indirect light from the directional sun or punctual lights. Those changes make the static bake stale and require a rebake for a fully updated result.
- A visibility-buffer performance or activation change. Probe lighting consumes its resolved GBuffer like any other deferred geometry.

## Decisions

### 1. Use a scene component and one deterministic, versioned binary asset per volume

Add `AdaptiveProbeVolume` as a standard `Component`, registered under that exact name in both scene deserialization and the inspector. It stores configuration and an `OptionalPathReference<ProbeVolumeAsset>`; it does not embed probe arrays in the scene. Multiple volumes use separate nodes. A shared `ProbeVolumeAsset` cache in `EntityManager` prevents duplicate decode/upload when components reference the same path.

The `.apv` file is a little-endian, magic-tagged binary containing:

- format, baker, placement, SH-layout, and hash-algorithm versions;
- baked world bounds, global grid origin, minimum spacing, and level count;
- brick records (integer grid origin, level, and atlas tile), brick/probe counts, and deterministic bake statistics;
- dense fine-cell indirection dimensions and descriptors;
- float32 RGB SH9 static radiance, original validity, and optional scalar SH9 sky visibility in their GPU packing order;
- effective bake settings and source fingerprints for geometry, transforms, materials, lights, placement, and quality;
- table/payload offsets, sizes, and a whole-payload integrity hash.

Probe positions are reconstructed from the global integer grid rather than serialized redundantly. The binary retains float32 data for deterministic hashing and headless inspection; GPU upload converts SH payloads to float16. Timestamps, elapsed time, worker count, progress, and transient status are excluded from the file so worker count cannot change its hash. Elapsed time is reported by the job/UI only.

Loading uses `AssetBackend` so loose and pak paths share code. Strict decode validates all counts, multiplication overflow, offsets, indices, dimensions, finite values, and payload hash before publishing an asset. Writing uses a complete sibling temporary file, flush, and atomic rename. A missing/corrupt/newer asset disables only probe lighting. A valid stale asset can remain visible with an explicit stale state; it is never reported as current and never triggers a runtime bake.

A typed `PathReference` gives archive traversal the asset path, but cook code must also add `.apv` to passthrough assets explicitly. The loader keeps CPU data available without an RHI device and creates GPU resources only when a device exists. `MergeInto` transfers the asset cache. Save As does not implicitly copy sidecars; the sample keeps probe files under stable scene-relative `ProbeVolumes/` paths and documents that behavior.

### 2. Bake world-axis nested bricks; volume transforms are bake inputs, not runtime transforms

At bake time, transform the component's local bounds to a world AABB. The asset owns that world-space grid. Moving or rotating the component later marks the bake stale rather than moving baked lighting. This avoids scale-polluted TRS reads and makes runtime sampling independent of live scene transforms.

Let minimum spacing be `s0`, level `l` spacing be `s0 * 3^l`, and every brick span three probe intervals. Start with a grid of coarsest bricks covering the bounds. Recursively split a candidate into 3x3x3 children while its geometry score requires refinement and the next spacing is not below the configured minimum. All coarse base bricks remain allocated so the volume has a defined fallback even in empty space.

The geometry score is a versioned deterministic function of the candidate's overlapped static triangle count, clipped surface-area estimate, and distance influence. Meaningful nearby surfaces refine toward the minimum; empty and low-influence regions remain coarse. Exact thresholds belong to `ProbePlacement.cpp` and its fixtures, not scene serialization. Increasing the placement algorithm version invalidates old fingerprints.

All levels are aligned to one global minimum-spacing integer lattice. A unique probe key is its integer lattice coordinate. Baking unique keys once ensures coincident same-level brick boundary probes receive identical values and reduces duplicate work. Brick packing is sorted by level and integer origin, never by hash-map iteration or worker completion order.

The dense indirection texture has one cell per finest brick footprint (`3*s0`). Every leaf brick fills its covered cells with its atlas index and level. This duplicates a small descriptor rather than SH data and makes runtime finest-level lookup one nearest fetch. Placement fails before baking if indirection dimensions, atlas dimensions, brick count, or byte budget exceed validated RHI/host limits; the error asks for larger minimum spacing or smaller bounds. Sparse indirection pages and streaming are deliberately deferred.

### 3. Build an immutable full-detail CPU snapshot and a small triangle BVH

The game-thread preparation phase enumerates eligible geometry from the whole scene, not the camera-frustum render query. It forces and flushes required full-detail source meshes, then copies/welds immutable bake records containing world vertices, geometric normals, material diffuse/emissive inputs, light parameters, stable source IDs, and source content hashes. Alpha-tested and transparent surfaces are excluded initially; opaque static whole meshes, instances, and cluster source meshes share the same triangle record path. No worker dereferences a scene, component, entity manager, streamer, or RHI object.

A binned or median-split BVH with stable triangle ordering supports closest-hit and any-hit queries. Leaf size, split ties, ray epsilon, and transform handling are fixed by the baker version. Brute-force fixtures validate rays, nonuniform/negative transforms, backfaces, and shadow visibility before Sponza baking.

Each probe uses a seed derived only from its global integer key and bake settings. Uniform-sphere low-discrepancy directions estimate incoming radiance:

```text
SH9_rgb = (4*pi/N) * sum(hitRadiance(direction) * Y9(direction))
```

At a hit, next-event estimation evaluates enabled directional, point, and spot lights with their existing color/intensity, falloff, cone, and visibility conventions; diffuse albedo and emission determine outgoing radiance. Configured additional bounces recurse with deterministic per-bounce sample sequences. Sky misses do not add radiance to this static dataset. Existing real-time direct lighting on the final receiver is unchanged; the bake only supplies indirect radiance.

Independent probe tasks and fixed-order serialization make one-worker and multi-worker bakes bit-identical. Cancellation checks occur per probe and per bounce batch. Partial results never enter the asset cache. Initial editor preparation may block while full-detail assets are flushed; BVH construction, placement, and tracing run on bounded workers, with completion integrated on the main thread.

### 4. Share one SH basis and an outgoing-diffuse normalization across CPU and shaders

Add a small `SH9` engine header used by native tests, the baker, sky projection, and GLSL include code. It defines coefficient order, basis constants, world-axis convention, cosine convolution, and safe final reconstruction. CPU/GPU golden vectors prevent basis or coordinate drift.

Probe coefficients represent incoming radiance. Runtime evaluates `E/pi`, not unnormalized irradiance, because `PbrCombine` adds outgoing radiance after direct lighting and before albedo multiplication. Thus a constant incoming radiance `L` on an unoccluded Lambertian receiver reconstructs `L`, matching the units of the existing ambient term. Final RGB is clamped to finite nonnegative values to contain L2 ringing; negative intermediate coefficients remain valid data.

The static indirect and sky paths are separate:

```text
probeDiffuse = EvaluateSH9(staticSH, normal) + skyDiffuse
skyDiffuse, occlusion off = existingAmbient
skyDiffuse, occlusion on  = EvaluateSH9(currentAmbientSH, normal)
                               * clamp(EvaluateSH9Scalar(skyVisibilitySH, normal), 0, 1)
```

`skyVisibilitySH` is the uniform-sphere SH2 projection of binary/soft static sky transmittance. An unoccluded function is constant one and therefore reproduces the ambient reference exactly at SH2 precision. Multiplying two directionally evaluated SH fields is an intentional approximation, not an exact triple-product sky integral; it is cheap, stable, and preserves directional occlusion and time-of-day color. It does not update baked sun/punctual bounce lighting.

### 5. Generate ambient SH from the existing sky-view LUT on the GPU

Extend `SkyAtmosphere`'s render-resource owner with a 7x1 RGBA16F ambient-SH target. After the sky-view LUT is updated and only when a valid sky-occlusion consumer exists, a fragment pass integrates a fixed uniform-sphere direction set and writes the same 27-float RGB SH9 packing used by static probes. Sky-view direction mapping supplies atmosphere radiance for each direction; sun/moon discs and clouds are naturally absent because they are downstream of that LUT.

The target is generated on atmosphere/sun/viewer-height dirtiness, not read back to the game thread. Its texture pointer is snapshotted with the existing sky resources and bound to probe rendering. With no active atmosphere, the probe shader uses the existing constant ambient uniform instead. Scenes without sky-occlusion volumes do not add this pass. This reuses the sanctioned `PacketSky::owner` render-resource exception; the new probe component itself has no render-thread owner pointer.

### 6. Use dilation and validity-aware quality sampling, then initialize adaptive seams coarse-to-fine

Bake validity before dilation. A conservative inside-geometry classifier combines nearest-surface/backface evidence with multi-direction ray parity where possible, recognizing that open meshes such as Sponza are not globally watertight. Invalid raw probes are retained for diagnostics but are not allowed to contribute black or unrelated lighting.

Dilation iterates deterministically over same-level neighbors, filling invalid SH and sky values from valid neighbors while preserving original validity in a separate channel. It never overwrites a valid probe. Dilation precedes seam initialization.

For each fine/coarse shared face, evaluate the adjacent coarse field at every fine boundary probe and replace the fine boundary static SH, sky SH, and validity with those values. Factor-of-three nesting makes trilinear evaluation on the shared face continuous. Process levels coarse-to-fine so multi-level boundaries use completed coarse data.

The normal runtime path hardware-interpolates the dilated 3D atlases. If interpolated original validity is one, all contributing probes were valid and this is the final result. Near mixed-validity cells, the shader tries at most three bounded sample positions along the world normal using the component's centimetre normal bias scaled by local spacing. A fully valid retry uses the fast path. If none is fully valid, the quality path fetches the eight corners explicitly, zeroes invalid-corner weights, renormalizes, and evaluates that result; zero total weight falls back to a coarser valid brick or existing ambient. Dilation remains useful as a safe fallback, not as a substitute for original-validity diagnostics.

This follows the PDF's partition-of-unity/locality goals and Unity's validity/retry behavior while retaining brick trilinear interpolation. It does not add tetrahedral search or extrapolation.

### 7. Pack fixed 3D atlases and a dense indirection texture; avoid bindless sampling

Each brick occupies a 4x4x4 tile in a 3D atlas. Static RGB SH9 plus original validity occupies 27 + 1 channels, exactly seven RGBA16F 3D textures. Optional scalar sky SH9 occupies three RGBA16F 3D textures, with unused channels zeroed. An RGBA32F nearest 3D indirection texture stores atlas index and level. All textures are created and uploaded through RHI from the binary payload, never through KTX2.

For a world sample, one indirection fetch identifies the finest brick. The brick origin is derived from its level-aligned integer cell; local position gives the trilinear probe coordinates. Hardware sampling remains inside the selected 4x4x4 tile because sampling occurs between probe centers. Explicit corner fetches use the same tile address. Atlas tiles are packed deterministically within backend 3D dimension limits.

One probe draw binds at most:

- seven static SH 3D textures;
- three sky SH 3D textures, or dummy 3D textures when disabled;
- one indirection 3D texture;
- one 2D ambient-SH texture, or a dummy;
- two GBuffer normal/depth textures.

This fixed 14-sampler budget fits the GL baseline and avoids descriptor indexing. Every sampler is bound every draw. A separate fullscreen probe pass prevents these textures from competing with direct-light shadow samplers.

### 8. Insert one deferred probe stage before PBR combine

Add `pass_probe_volume` after direct `pass_light` and before `pass_combine`, with GBuffer normal/depth inputs and an `hdr_probe` RGBA16F output. Reconstruct view position from linear depth, transform position and octahedral normal to world space using packet camera matrices, and skip far-depth sky pixels.

The target is cleared to `(0,0,0,0)` only when at least one valid enabled volume exists. For each volume, a fullscreen draw discards pixels outside its baked world bounds and writes `(probeDiffuse, 1)` inside. Draw order is the reverse of deterministic winner order, so the last writer has highest priority, then smallest containing bounds, then earliest stable scene order. This supports overlap without sampler arrays. There is no cross-volume fade.

`PbrCombine` receives `hdr_probe` and a uniform gate. When the gate is off it executes the existing ambient path unchanged. When on, alpha zero selects existing ambient and alpha one selects the probe result; albedo is still applied once in the existing combine code. No GBuffer layout change is needed, so ordinary, indirect-cluster, and visibility resolve share the feature automatically. Missing shader/resource preparation disables the gate and logs a diagnostic rather than sampling incomplete generations.

Transparent, ocean, clouds, particles, and LDR Lambert remain unchanged. The probe pass is fragment-only and uses no compute, storage image, or native backend API, so the same shader source participates in ordinary GLSL compilation and the Metal/Vulkan Slang/SPIRV-Cross/cook path.

### 9. Publish probe GPU generations through frame packets and existing retirement rules

`ProbeVolumeAsset` owns immutable CPU bytes and a render-side generation containing all 3D textures and layout values. Game-thread gather copies volume selection data, settings, debug mode, and shared asset-generation references into `FramePacket`; it does not hand the render thread a component pointer. Texture upload/replacement is dispatched through RHI ownership rules, and packets retain the referenced generation until frame completion. Backend deferred destruction handles final native retirement.

Probe assets are not demand-streamed and do not reuse streamed texture identities. Conversely, bake preparation uses the streamer's immediate full-detail/flush API and never treats the currently resident render LOD as source truth. Baseline streaming/visibility smoke tests run before feature work on macOS so failures from the recently merged Windows fixes are identified as pre-existing rather than hidden under GI changes.

### 10. Share the baker across editor, CLI, diagnostics, cook, and tests

Add an engine-level `ProbeBakeJob` with explicit Prepare, Run, Integrate, Cancel, and status states. The editor inspector exposes settings, fit bounds, placement preview, bake/cancel, progress, counts, elapsed time, asset path, and current/stale/error state. Placement preview calls the same deterministic builder and retains only editor-only visualization data. Successful integration updates the asset reference/fingerprint and marks the scene dirty; cancellation preserves the old generation.

`furye-cli bake-probes` uses the same job synchronously with no RHI device. It can bake all enabled volumes or one named volume, apply per-run sample/bounce/job overrides, and write an explicit output only for a single selection. Errors and cancellation return nonzero. Minimal Lua bindings expose the component getter, asset status/hash, and deterministic counts for semantic tests rather than duplicating bake logic in Lua.

Relevant editor scene mutations invalidate cached source fingerprints by eligible input category; full fingerprint checks also run on bake, save, and cook. Cameras and debug settings are excluded. Runtime does not rescan/hash the scene every frame.

Viewport debug modes visualize bounds, bricks by level, probes colored by evaluated SH, original/dilated validity, and sky visibility. A probe-pass debug mode visualizes selected level, validity/retry result, or interpolation weights. Helpers are editor-only and are never saved. Cook registers all new pipeline and runtime-generated ambient/probe shader permutations and includes `.apv` as a validated passthrough payload.

### 11. Use focused fixtures first, then Sponza and existing render paths

Native tests cover SH golden values, BVH-versus-brute-force rays, deterministic placement, unique probe keys, indirection lookup, validity/dilation, seam continuity, binary corruption, and worker-independent hashes. Headless Lua tests cover every component field in JSON/BIN, clone, registry inventory, `MergeInto`, cook references, missing/stale/corrupt fallback, and CLI failure codes.

Small lit-room, two-wall color-bleed, thin-wall, fully occluded, and unoccluded-sky fixtures establish quantitative lighting behavior before a large scene. The Sponza project is generated reproducibly from `Projects/samples/sponza/Sponza.bin`, then saved under `Projects/sponza_gi/` with explicit HDR PBR, shadows/direct lights, atmosphere, fitted volume, and named inspection cameras. Its checked-in setup/bake scripts are the source of the generated scene and probe payload; no second source model is maintained.

Sponza comparisons include probe on/off, static/dynamic receiver agreement, placement/validity views, and noon/sunset with one unchanged asset. The sunset comparison is explicitly a sky-only update: baked sun/punctual indirect remains the old bake and is reported stale if those lights change. A separate eligible small cluster/tank fixture validates visibility-versus-indirect-GBuffer probe parity because Sponza's 103 submeshes exceed the current cluster batch limit.

Render validation records semantic asset/path/mode assertions before screenshots, then probe-on/off and backend image comparisons, render-thread on/off, cook/pak with loose assets absent, and ASAN. Native Metal and available Vulkan/OpenGL lanes run on macOS. Native Windows validation is recorded separately if a host is available; MoltenVK results are not presented as native Windows Vulkan evidence.

## Risks / Trade-offs

- [CPU Monte Carlo baking is slow on Sponza] -> Start with small fixtures, share the BVH, bake unique lattice probes once, bound workers, support cancellation, and expose sample/bounce presets. Do not silently reduce source LOD or determinism for speed.
- [Dense fine-cell indirection wastes memory in large volumes] -> Enforce an explicit preflight budget and actionable spacing/bounds errors. Sparse pages and brick streaming remain a later change rather than hidden unbounded allocation.
- [Ten SH 3D textures and mixed-validity corner fetches are costly] -> Use a separate pass with a fixed sampler budget, hardware trilinear for fully valid cells, and expensive eight-corner quality work only near invalid probes. Measure before adding compression or bindless complexity.
- [L2 ringing produces negative colors or visible directional artifacts] -> Share tested basis/convolution code, preserve signed coefficients, clamp only final RGB, use sufficient sky/path samples, and provide debug views. L3 or windowing is not added speculatively.
- [Open/non-watertight geometry makes inside classification unreliable] -> Use conservative nearest-surface and multi-ray evidence, dilation, normal retries, thin-wall fixtures, and original-validity visualization. Do not claim leak-free output for arbitrary open meshes.
- [Adaptive boundaries still pop due to classification or lookup error] -> Test coarse/fine faces with synthetic linear fields, use deterministic level lookup and coarse-to-fine boundary initialization, and inspect the level debug view.
- [Sky visibility multiplication is only an approximation] -> Validate the unoccluded identity and covered-courtyard response, document that exact directional triple-product integration and dynamic sun bounce are not provided, and avoid calling it real-time GI.
- [Time-of-day changes leave baked directional-light indirect stale] -> Surface stale lighting explicitly, keep the sky-only comparison labeled, and require a rebake for fully updated sun/punctual indirect. Scenario blending is out of scope.
- [Recent streaming changes leave the baker with coarse or missing source data] -> Force and flush full detail before immutable snapshot, hash the actual payload, test low-residency versus full-residency equivalence, and run baseline streaming tests before GI integration.
- [A new sampler or GBuffer assumption breaks Metal/Vulkan/OpenGL or visibility resolve] -> Keep GBuffer unchanged, bind all 14 samplers including dummies, share shader includes, run cross-compilation and execution on each available backend, and compare visibility against the common deferred path.
- [Render-thread replacement uses freed atlas textures] -> Retain immutable generations in packets and retire through RHI/backend barriers; test rebake/toggle/resize under ASAN and both render-thread modes.
- [Cook discovers the typed path but omits the binary or runtime-generated shaders] -> Add explicit passthrough collection and dynamic shader registration, then boot an isolated pak and assert the active probe generation and shader path.
- [Editor open/MergeInto or Save As loses the asset] -> Transfer the asset cache on merge, use stable scene-relative paths, test cook references and reload, and document sidecar staging instead of implying generic Save As relocation.
- [Worker scheduling changes the asset hash] -> Seed by integer probe key, avoid shared RNG and unordered reductions, sort every table, and exclude timing/thread metadata from the binary.

## Migration Plan

1. Build and run the existing macOS headless/render smoke lanes at the merged master baseline. Record any streaming/visibility regressions before adding probe code.
2. Add SH9, BVH, placement, binary schema, and native fixtures with no renderer changes. These are independently testable and establish deterministic data.
3. Add the component, asset cache/path reference, headless CLI, serialization/merge/cook discovery, and stale/missing fallback. Existing scenes remain unchanged because no component is added automatically.
4. Implement the CPU bake job, cancellation, dilation/seams, sky visibility, and small lighting fixtures. Validate CLI/editor hash equivalence before Sponza.
5. Add GPU generations, the deferred probe pass, PBR combine gate, and fixed-backend shader/cook coverage. Keep the no-volume gate as the rollback path.
6. Add sky ambient projection, editor UI/debug views, Sponza generation/bake scripts, and documentation.
7. Run native/headless/render/pak/render-thread/ASAN validation on available macOS backends, then native Windows validation where available. Rollback is component disable/removal and pipeline gate-off; no scene-format migration or asset conversion is required for old scenes.

## Open Questions

No architectural blocker remains. Initial geometry-score thresholds, Sponza sample/bounce presets, normal-bias scale, and memory budgets are tuning values to be established by the focused fixtures and recorded measurements rather than presented as Unity-equivalent defaults. Native Windows execution depends on host availability and remains an explicit validation result, not an assumption from macOS Vulkan compatibility runs.

## References

- Unity Adaptive Probe Volumes concept: https://docs.unity.com/en-us/engine/6000.6/manual/lighting-overview/lighting/probevolumes/concept
- Unity 6 GI and sky-occlusion overview: https://unity.com/blog/engine-platform/new-ways-of-applying-global-illumination-in-unity-6
- Robert Cupisz, Light Probe Interpolation Using Tetrahedral Tessellations: `/Users/sindney/Downloads/Cupisz_Robert_Light_Probe_Interpolation.pdf`
- Current HDR pipeline: `examples/Resource/Pipeline/DeferredLightingPBR.json`
- Current asset streaming contract: `docs/ASSET_STREAMING.md`
- Current visibility-buffer contract: `docs/VISIBILITY_BUFFER.md`
