## Context

GPU cluster LOD now performs instance compaction, DAG-cut selection, cluster culling, visible-record generation, and indexed indirect submission on the GPU. `DeferredPipeline` invokes `ClusterRenderer` inside the existing opaque pass; its compacted 16-byte `VisibleRecord` values already link an instance, global cluster, mesh, and material batch. The final geometry stage still uses hardware rasterization into the deferred GBuffer. This is effective for draw submission and LOD, but subpixel triangles are inefficient for fixed-function rasterization and every rasterized fragment can run material shading before depth overdraw is resolved.

The existing deferred renderer owns the engine's material decoding, linear-depth GBuffer contract, clustered lighting, shadows, sky, transparency, screen-space effects, and postprocessing. Those systems consume the GBuffer and depth at established points in the frame. Replacing them with a separate forward visibility renderer would duplicate material and lighting behavior and would still need to synthesize GBuffer data for screen-space effects.

Metal and Vulkan already share compute, storage-buffer, indirect-draw, readback, shader-cross-compilation, and render-thread lifetime infrastructure. The fast path adds a 64-bit atomic visibility word written by compute and fragment shaders. Native Metal exposes 64-bit `atomic_min_explicit`/`atomic_max_explicit` on Apple8/Apple9-family devices, but the pinned SPIRV-Cross cannot emit 64-bit MSL atomics, so Metal's raster writers require native MSL modules. Resolve does not need 64-bit atomics and can read the storage as 32-bit word pairs through the existing cross-compiler.

A scratch probe compiled and ran native MSL 3.1 on this Apple M4 Pro. Compute and fragment 64-bit atomic minimum both produced the expected packed words, and two covering triangles produced distinct fragment primitive IDs with the second triangle winning the intended tie-break. The passing output was `device=Apple M4 Pro apple8=1 apple9=1 compute=4000000000000002 fragment=3000000000000006`. Indexed-indirect primitive-ID semantics and cross-compiled 32-bit-pair resolve remain integration probes.

MoltenVK exposes neither the required Vulkan 64-bit buffer-atomic feature nor indexed indirect draw count. A synchronized 32-bit two-pass, software-only compatibility mode is therefore required for a full Vulkan-on-macOS visibility run. Native Windows Vulkan can select the packed 64-bit hybrid path when its queried features pass. These optional features must not raise legacy device requirements, and compatibility-layer results must be reported separately from native Vulkan results.

## Goals / Non-Goals

**Goals:**

- Route small projected clusters through compute rasterization and large clusters through hardware rasterization, with both routes writing one depth-ordered visibility buffer for supported unmasked materials.
- Reuse the existing cluster selection, culling, visible-record, indirect-batch, asset, and frame-packet contracts.
- Resolve only the winning surface at each pixel into the existing GBuffer and depth, preserving material, lighting, debug, transparency, and postprocess behavior.
- Implement native Metal first with 64-bit native-MSL raster writers, then the shared Vulkan path with a packed 64-bit native path, a 32-bit two-pass MoltenVK compatibility mode, and a native Windows validation lane.
- Keep indirect cluster GBuffer and whole-mesh rendering as safe fallbacks without duplicating eligible geometry.
- Add focused atomic/raster tests, scene parity checks, packaged runs, statistics, and measurements that isolate raster and resolve costs.

**Non-Goals:**

- A second lighting pipeline, bindless material system, virtual-texture pipeline, geometry streaming, or new cluster-LOD asset format.
- HZB occlusion culling, cluster-specific shadow/secondary-view rendering, masked or custom-material visibility variants, skinned meshes, transparency, vegetation wind, billboards, or HISM migration. Masked and unsupported custom materials retain indirect cluster GBuffer rendering so alpha discard cannot leave a hole over the next visible surface.
- OpenGL visibility rendering. OpenGL retains its current paths.
- CPU readback of counts or visibility data in normal rendering.
- A claim that visibility mode eliminates the GBuffer or guarantees a speedup on every scene. The initial design reduces geometry-overdraw shading and GBuffer traffic while retaining one resolved GBuffer.

## Decisions

### 1. Extend the deferred pipeline instead of adding a parallel lighting pipeline

Add a visibility geometry mode to the existing cluster/deferred path. Cluster selection and culling remain upstream; deferred lighting and everything downstream remain unchanged. Only eligible opaque cluster submission is replaced:

```text
existing cluster selection and culling
  -> visible-record route classification
  -> packed visibility clear
  -> compute raster for small clusters
  -> indirect hardware visibility raster for large clusters
  -> per-material visibility resolve into the existing GBuffer and depth
  -> unchanged deferred lighting and postprocessing
```

The existing indirect cluster GBuffer mode remains compiled and selectable. Unsupported visibility requests, masked materials, and custom materials without an explicit visibility implementation use that mode when valid, then whole-mesh fallback otherwise. Mixed material sets are partitioned before submission so no instance appears in both paths. As in the current cluster renderer, all modules, pipelines, resources, and budgets are preflighted before any geometry output; a late visibility failure cannot safely redraw a partially resolved set. No new scene pipeline type is required.

A direct-to-lighting visibility resolve was rejected because it would need a second implementation of clustered lighting and would still need GBuffer outputs for SSAO, SSR, debug views, and other existing consumers. A separate pipeline would increase mode combinations without removing those dependencies.

### 2. Route whole visible clusters, preserving current indirect command granularity

Classify each culled visible cluster by its conservative projected screen bounds. Clusters below a tunable pixel-size threshold use software rasterization for all of their triangles; larger clusters use the existing indexed indirect machinery with a visibility fragment shader. Route selection happens after LOD selection and frustum/cone culling and never changes the selected DAG cut.

Whole-cluster routing fits the asset's approximately 128-triangle clusters and avoids splitting index ranges or emitting a triangle twice. A cluster's route is stored in or derived from its visible record. On the hybrid path, command generation emits indirect arguments only for hardware-routed records, while software dispatch consumes the compacted visible-record list and skips large records. On a visibility-capable device without indirect-count support, every cluster takes the software route and no indirect capability is required for visibility activation; indirect cluster GBuffer remains a separate fallback mode.

The first software dispatch uses the already budgeted visible-record upper bound with an early exit beyond the GPU-written visible count. This avoids a new indirect-dispatch API and CPU readback. Statistics distinguish empty work-items from rasterized triangles so this cost can be measured. A later GPU-driven dispatch optimization can replace the upper-bound dispatch without changing visibility encoding.

Per-triangle routing was rejected because one indirect indexed command currently covers one cluster index range. Splitting mixed clusters would require additional index compaction and substantially more atomic/list storage before the basic path is proven.

### 3. Use a packed 64-bit fast path and a synchronized 32-bit compatibility path

Allocate one 64-bit storage-buffer word per pixel. Use `atomicMin` with this encoding:

```text
bits 63..32: sortable positive float depth bits
bits 31..7:  visible-record index (25 bits)
bits 6..0:   triangle index within the cluster (7 bits)
empty:       0xffffffffffffffff
```

Use the same positive linear view depth divided by camera far that the existing GBuffer writes through `gl_FragDepth`, clamped to [0,1]. For finite positive floats in that range, IEEE bit patterns preserve numeric ordering, so the high 32 bits provide a sortable depth key and can be written directly back to geometric depth during resolve. The low bits make equal-depth results deterministic. The triangle index is required during resolve; a visible-record index alone cannot identify which of the cluster's triangles won the pixel.

The visible-record budget is capped at 2^25 records, and the cluster payload contract already bounds a cluster to at most 128 triangles. Budget validation occurs before submission. Resolve reconstructs depth from the high word and decodes record and triangle indices from the low word. On little-endian Metal and Vulkan targets, resolve binds the same bytes as 32-bit word pairs, so SPIRV-Cross never needs to emit 64-bit integers or atomics for material resolve.

Unsynchronized independent 32-bit depth and ID updates are forbidden because they can pair one fragment's depth with another fragment's identity. The Vulkan compatibility mode instead uses two 32-bit buffers and two complete software-raster passes:

```text
clear depth = 0xffffffff and identity = 0xffffffff
raster pass 1: atomicMin(depth[pixel], triangleDepth)
barrier
raster pass 2: if depth[pixel] == triangleDepth:
                   atomicMin(identity[pixel], triangleIdentity)
barrier
resolve depth and identity
```

Freezing depth before identity selection keeps the pair consistent and gives equal-depth ties to the lowest identity. Compatibility mode routes every cluster through software, so MoltenVK needs neither 64-bit atomics nor indirect draw count. It doubles software raster work and is a functional path, not a native-performance substitute. Capable native Vulkan devices use the packed 64-bit hybrid path and may run the compatibility path as an A/B correctness reference.

Native Metal remains gated on the 64-bit one-pass path as requested; it does not silently substitute the slower compatibility algorithm. If its native MSL compute or fragment 64-bit minimum cannot execute, implementation stops for discussion.

### 4. Keep clipping, projection, and interpolation semantics identical across native and shared shaders

Implement one canonical algorithm for transforming a cluster triangle, clipping it against the near plane, producing viewport coordinates and sortable linear depth, and evaluating screen-space coverage. Near clipping preserves weights relative to the original three vertices so resolve can reproduce the same clipped topology and perspective-correct attributes. Vulkan and compatibility raster/resolve variants share GLSL routines. Metal uses native MSL for the 64-bit software and hardware-visibility writers, while its material resolve remains cross-compiled GLSL; those implementations must mirror the canonical algorithm and pass the same CPU/golden raster fixtures.

The software kernel uses one workgroup per visible record and one thread per triangle, up to the cluster payload limit. Each thread handles only software-route records, clips and rasterizes its triangle, bounds-checks pixel coordinates, and performs the mode's atomic update per covered pixel. Screen-space barycentrics and reciprocal clip W reconstruct the same perspective-correct linear view depth and vertex attributes as hardware interpolation. Backface culling, winding, viewport Y orientation, and depth convention follow backend capabilities rather than hard-coded OpenGL assumptions.

The resolve fetches the winning triangle's original indices and vertex streams, reruns the same transform/clip algorithm, and computes original-vertex weights at the pixel. Golden cross-backend fixtures are necessary because Metal raster and resolve use different shader languages, especially for near-plane-crossing triangles. Fixed-point rasterization and specialized tile binning are possible later optimizations, not prerequisites for the first correct implementation.

### 5. Hardware rasterization writes visibility through fragment atomics, not a second depth target

On the 64-bit hybrid path, large clusters keep their visible-record-driven indirect vertex path. The visibility fragment shader receives the flat visible-record index, the hardware fragment primitive ID within the current one-cluster draw, and the same perspective-correct linear view-depth varying used by GBuffer rendering. It packs those values and executes the same `atomicMin` as software rasterization. Metal supplies native-MSL vertex and fragment functions for supported static vertex layouts; Vulkan uses the common GLSL/SPIR-V path. The backend probe must prove that fragment primitive IDs reset and address triangles correctly for indexed indirect commands. The 32-bit compatibility path routes all clusters through software and has no hardware-visibility variant.

The pass binds the existing GBuffer render-target dimensions but disables all color writes and depth testing/writes. Disabling depth is required: legacy depth or an earlier cluster fragment must not prevent a later fragment from recording its candidate in the atomic visibility buffer. The atomic word, not the hardware depth attachment, selects the cluster winner. Using existing attachment layouts avoids requiring a new attachment-less RHI render-pass variant.

A separate hardware depth-plus-ID target was rejected because it cannot share atomic ordering with the compute route without a conversion or another geometry pass. All large and small candidates therefore enter the same comparison regardless of submission order.

### 6. Resolve in material/mesh batches to reuse existing bindings instead of adding bindless materials

The current cluster batch key already includes mesh resources, material/descriptor state, graphics state, and cull state. Reuse that batch table for resolve. For each potentially visible material/mesh batch, bind its existing material uniforms, textures, mesh buffers, and a full-screen resolve pipeline. The fragment shader discards pixels whose winning record does not belong to the bound batch and shades the remaining pixels with the existing GBuffer material routines.

This avoids a new bindless texture/material ABI and keeps Metal argument-buffer and Vulkan descriptor behavior inside the established RHI. It also means a batch with no winning pixels still issues a conservative resolve draw; normal rendering cannot read back GPU counts to suppress it. Resolve batch count and shaded-pixel statistics will make this overhead visible. Dense scenes with many materials may need tile/material binning or bindless resolve later, but that is deliberately not hidden inside this change.

A single full-screen draw with arbitrary per-pixel texture bindings was rejected because the existing material system is per-draw and adding descriptor indexing across Metal, Vulkan, cook, and reflection would be a much larger independent project.

### 7. Compose with legacy opaque geometry at resolve, then keep the canonical downstream chain

Legacy initial PreZ and direct opaque draws exclude active visibility units as they currently exclude indirect cluster units. They render and write depth normally. Visibility rasterization does not modify that depth. Material resolve then runs with the existing GBuffer LESS depth test against legacy depth and writes the packed linear geometric depth for winning cluster pixels.

At a pixel where legacy geometry is nearer, resolve fails the depth test and leaves the legacy surface. Where the cluster winner is nearer, resolve replaces GBuffer and depth. Only one resolve batch owns a winning visibility record, so resolve batches do not overwrite one another with different materials at the same pixel. Empty visibility pixels leave legacy or cleared GBuffer values untouched.

Compute dispatches end the active Metal encoder or Vulkan render pass. Every resume of the opaque target uses `ClearMode::NONE`, preserving both legacy output and earlier resolve batches. Visibility storage is sized from the bound pass's actual viewport/output dimensions, which can differ from the window-sized frame-packet viewport in editor render targets.

Sky, transparency, screen-space effects, and postprocessing therefore see the same combined GBuffer and final depth as they do after indirect cluster GBuffer rendering. Shadow and secondary-view passes retain whole-mesh geometry and are not claimed as accelerated by this change.

### 8. Add narrow RHI capabilities and hazards, not native visibility APIs in renderer code

Extend RHI capability reporting for:

- compute and fragment 64-bit storage-buffer atomic minimum/maximum separately, with a precise `SupportsBufferAtomicMinMax64`-style fast-path capability;
- 32-bit storage-buffer atomics and the synchronized two-pass compatibility mode;
- fragment primitive IDs and indirect-count support for the hybrid route, without coupling software-only visibility to indirect count;
- storage-range limits and the validated visibility buffer size;
- successful native/cross-compiled execution probes for each advertised mode.

Use existing storage buffers, indirect resources, buffer readback, and command lists. Add combined vertex/index plus read-only storage usage so software raster and resolve can read the existing merged indices and source vertex streams without duplicate mesh copies. Add only the barrier/hazard expressions needed for clear-to-write, compute-write, fragment-write, resolve-read, and diagnostic readback. Metal `Barrier()` must issue a real buffer-scope memory barrier on the live compute encoder before ending it; Vulkan's broad barrier already covers initial correctness. GPU clear uses a non-reallocating operation. Native API feature names, MSL types, Vulkan pipeline barriers, Metal encoder fences, and resource usage declarations remain inside the backends.

Metal's native MSL raster modules explicitly select a language version with 64-bit minimum/maximum support and are packaged as backend-owned resources. Shared material resolve reads 32-bit word pairs and stays on the existing GLSL -> SPIR-V -> MSL/Vulkan toolchain. Vulkan's 64-bit path uses the same GLSL raster algorithm with 64-bit atomic extensions only when the logical device features are enabled.

The direct native Metal compute/fragment probe has passed on the M4 Pro. Integration probes must additionally prove indexed-indirect primitive IDs, native-MSL visible-record addressing, exact packed readback, cross-compiled 32-bit-pair resolve, and a graphics pipeline with attachment writes and depth disabled. Vulkan probes cover both the 64-bit fast path where available and the two-pass 32-bit path. A feature flag without execution evidence is insufficient.

### 9. Implement Metal first and keep Vulkan implementation independent of MoltenVK success

Metal implementation proceeds from the passing direct probe. It uses native MSL for packed 64-bit software and hardware-visibility raster writers, reflected per-stage buffer indices, explicit resource usage for indirect hardware-visibility commands, and encoder ordering that makes compute and fragment writes visible to resolve. Existing viewport, depth, readback, render-thread, cook, and pak conventions remain authoritative.

Vulkan implements the same neutral renderer with two capability-selected modes. The native fast path queries and enables 64-bit integers, buffer int64 atomics, and fragment stores/atomics, then uses hybrid routing when indirect count is available. The compatibility path uses common 32-bit GLSL compute rasterization twice and software-routes every cluster, allowing a complete MoltenVK visibility run without indirect count. These features remain optional for device creation so unsupported devices still run legacy rendering.

All available MoltenVK tests run on macOS, including the two-pass visibility path rather than only fallback. Native Windows validation executes the 64-bit and 32-bit probes and records the actual capability result. If dynamic packed atomics fail, the validated 32-bit two-pass path is the accepted native rendering and capture lane; no second supported device is required for this acceptance. Native capture validates the active software passes, indirect material fallback where present, resolve, barriers, and image parity. Compatibility-layer success is never presented as native Vulkan performance evidence.

### 10. Treat cook, diagnostics, and performance as part of the path, not follow-up polish

Add all route and resolve permutations to structured shader defines, DDC keys, runtime discovery, and pak manifests. Metal-owned probe or encoding resources are packaged through the same mechanism as existing native cluster resources. Packaged tests run without source shaders or host DDC.

Extend the existing default-off cluster controls with a default-off visibility request and automation override. Report requested and active modes separately. On-demand, frame-associated statistics add software/hardware triangle counts, atomic/coverage counters where practical, resolve batches/pixels, overflow, and fallback reasons. Normal frames do not read these values back.

Validation starts with synthetic triangles and atomic fixtures, then tank and a purpose-built dense/subpixel multi-material scene; Sponza is not a cluster benchmark while its 103-submesh layout exceeds the current batching limit. Compare selected sets, visibility/depth readback, GBuffer, final images, debug views, transparency, masked fallback, and mixed legacy geometry. Benchmark the existing indirect cluster mode against visibility mode with the same cut and camera, recording raster route counts, resolve batch cost, visibility allocation traffic, available pass timings, and whole-frame time. Native Metal currently lacks usable GPU timestamp coverage, so CPU and GPU measurements must be labeled rather than presenting CPU pass wall time as GPU time. Tune the cluster-size threshold from these measurements rather than claiming Nanite-equivalent performance in advance.

## Risks / Trade-offs

- [Metal native MSL and cross-compiled resolve diverge or indexed primitive IDs are incorrect] -> Keep the direct compute/fragment probe, add indexed-indirect and 32-bit-pair resolve probes, and stop if the required native 64-bit operations cannot execute rather than shipping split-word unsynchronized atomics.
- [The 32-bit compatibility pass pairs depth with the wrong identity] -> Freeze depth in pass 1, barrier, and allow identity writes only for exactly matching depth in pass 2; test equal-depth ties and randomized contention against the packed path.
- [Atomic traffic or upper-bound dispatch outweighs small-triangle savings] -> Measure per-route work, tune the size threshold, keep hardware routing for large clusters, and retain indirect GBuffer mode as a runtime fallback.
- [Per-material full-screen resolve becomes the bottleneck] -> Reuse conservative cluster batches initially, report empty resolve batches and shaded pixels, and defer tile/material binning or bindless resolve until measurements justify that separate complexity.
- [Software and resolve disagree on clipping, depth, winding, or barycentrics] -> Share shader routines and test near-plane, subpixel, equal-depth, non-uniform-scale, and backend-orientation fixtures against hardware references.
- [Fragment depth testing hides hardware visibility candidates] -> Disable depth and attachment writes in the hardware visibility pass; apply legacy occlusion only during resolve.
- [Packed ID truncation drops or aliases geometry] -> Enforce the 25-bit record and 7-bit triangle budgets before submission, move whole instances to fallback, and instrument every append.
- [Resolve duplicates or omits mixed legacy/cluster surfaces] -> Exclude active visibility units from every other opaque path and test both occlusion directions plus transparency against final depth.
- [Alpha discard at resolve hides the next visible cluster and leaves holes] -> Route masked and unsupported custom materials through indirect GBuffer rendering; add a mixed-material regression proving the fallback and unmasked visibility output do not overlap.
- [A late shader or pipeline failure partially resolves a batch set] -> Preflight every visibility and fallback module, pipeline, resource, and budget before emitting geometry, matching the existing cluster renderer's all-or-nothing preparation contract.
- [MoltenVK lacks 64-bit atomics and indirect count or behaves differently from native Vulkan] -> Run the software-only two-pass compatibility path on macOS, treat capabilities as queried results, and leave native Windows 64-bit validation and performance as explicit acceptance tasks.
- [Render-thread reuse races atomic or resolve resources] -> Allocate, clear, read back, and retire through RHI/render-thread ownership; run toggle, resize, pak, and AddressSanitizer lanes with render thread enabled.
- [Packaged shader discovery silently selects fallback] -> Assert active route and resolve statistics in pak tests, and version every new structured define and backend-owned shader artifact.

## Migration Plan

1. Retain the passing native Metal direct atomic probe, add indexed-indirect/primitive-ID and cross-compiled resolve probes, and expose neutral fast/compatibility capabilities. Stop for discussion if native Metal cannot satisfy the compute-plus-fragment 64-bit contract.
2. Implement packed visibility storage, canonical clipping/raster routines, native MSL writers, and synthetic compute-raster/resolve fixtures while the existing cluster GBuffer path remains default.
3. Add route classification, hardware fragment visibility, per-material resolve, mixed-depth integration, and whole-instance fallback on native Metal.
4. Add editor/debug/statistics, DDC/cook/pak coverage, tank and dense-scene parity, render-thread, AddressSanitizer, and performance validation on Metal.
5. Implement Vulkan feature enablement, SPIR-V, descriptors, barriers, the 64-bit hybrid path, and the 32-bit software-only compatibility path. Run the complete available MoltenVK visibility lane and record any remaining compatibility-layer limitation explicitly.
6. Complete native Windows Vulkan validation, capture/replay, packaged execution, and performance. Accept the validated 32-bit compatibility lane when dynamic packed execution fails, without requiring another host. Rollback at every stage uses the visibility setting; no asset or scene migration is required.

## Open Questions

Native direct Metal 64-bit compute/fragment atomics and direct-draw primitive IDs are confirmed on the M4 Pro. Indexed-indirect primitive-ID behavior, native-MSL vertex layout integration, and cross-compiled 32-bit-pair resolve remain implementation probes rather than architectural blockers. The software/hardware cluster-size threshold is a tuning parameter established by measurements. Native Windows validation accepts the 32-bit compatibility lane when dynamic packed execution fails, while recording the precise capability result and native performance separately.

## References

- Nanite, SIGGRAPH 2021: https://advances.realtimerendering.com/s2021/Karis_Nanite_SIGGRAPH_Advances_2021_final.pdf
- Existing cluster design: `openspec/changes/archive/2026-11-17-add-gpu-cluster-lod/design.md`
- Metal Shading Language Specification: https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf
- Vulkan physical-device features, including 64-bit atomics: https://docs.vulkan.org/spec/latest/chapters/features.html
