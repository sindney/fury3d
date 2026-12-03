## 1. Native probes and neutral RHI contract

- [x] 1.1 Retain the passing Apple M4 Pro scratch result and add a registered native Metal runtime probe for 64-bit storage-buffer atomic min/max in compute and fragment shaders, including concurrent packed depth/identity updates and exact readback; stop for user discussion if Metal cannot execute the required operations.
- [x] 1.2 Extend the native-MSL probe through indexed indirect rendering to validate fragment primitive IDs, linear-depth varyings, disabled attachment/depth writes, and per-draw visible-record identity; separately verify that cross-compiled resolve reads packed storage as 32-bit word pairs without emitting 64-bit MSL atomics.
- [x] 1.3 Probe Vulkan and MoltenVK 64-bit integer, buffer-atomic, fragment-store/atomic, primitive-ID, indirect-count, and cross-compilation support, plus the common 32-bit two-pass software path; record native and compatibility-layer results separately without making unsupported legacy devices fail startup.
- [x] 1.4 Define neutral fast/compatibility capability fields, packed-word and 32-bit-pair constants, record/triangle budget checks, combined vertex/index-plus-storage usage, and required clear/write/read hazards with native API layout/default unit tests.

## 2. Metal visibility RHI foundation

- [x] 2.1 Implement Metal visibility capability reporting from validated native-MSL device and shader support, with explicit stage-specific diagnostics, an explicit supported MSL language version, and no device-name assumptions.
- [x] 2.2 Implement Metal compute/fragment storage hazards with real buffer-scope compute memory barriers, non-reallocating visibility clear, pass resumes with `ClearMode::NONE`, diagnostic readback, and in-flight resource retention.
- [x] 2.3 Implement Metal combined mesh-buffer storage binding and per-stage reflected/native indices for native-MSL compute software raster, native-MSL indirect fragment visibility, and cross-compiled fullscreen resolve, including indirect resource usage declarations.
- [x] 2.4 Add a registered Metal visibility RHI smoke test proving packed atomic winners from both shader stages, primitive IDs, depth ordering, attachment preservation, resize clearing, and no legacy-path regression.

## 3. Shared cluster routing and Metal rasterization

- [x] 3.1 Add immutable frame-packet visibility mode inputs and three-way activation diagnostics; limit visibility to supported built-in unmasked opaque static materials while masked/custom instances retain indirect cluster or whole-mesh rendering without duplication.
- [x] 3.2 Add persistent pass-viewport-sized 64-bit visibility storage and frame-owned clear/readback resources, covering editor render-target dimensions, resize, empty targets, and the 25-bit visible-record budget.
- [x] 3.3 Split cluster culling output into software and hardware routes using conservative projected cluster bounds and a tunable threshold; emit indirect GBuffer/visibility arguments only for their intended modes while preserving selected cuts and stable visible-record indices.
- [x] 3.4 Implement canonical GLSL and mirrored native-MSL routines for merged-index/source-vertex reads, world/view transforms, near-plane clipping with original-vertex weights, viewport orientation, face culling, linear depth, packed IDs, coverage, and perspective-correct interpolation, with shared CPU/golden fixtures.
- [x] 3.5 Implement bounded native-MSL compute rasterization with one 128-thread workgroup per visible-record upper-bound entry, GPU-count early-out, large-route skip, per-triangle clipping/rasterization, packed atomicMin, and route/overflow counters without normal-frame readback.
- [x] 3.6 Implement native-MSL indirect hardware visibility vertex/fragment shaders and pipelines using flat record IDs, fragment primitive IDs, and linear-depth varyings, with color writes and depth test/writes disabled and exactly one route per cluster.
- [x] 3.7 Preflight every visibility and fallback module, pipeline, mesh buffer, and budget before geometry output; preserve all-or-nothing preparation and deterministic whole-instance fallback on any failure or overflow.

## 4. Material resolve and deferred integration on Metal

- [x] 4.1 Add visibility-resolve variants of supported GBuffer material shaders that decode the winning 32-bit depth/identity word pair, reconstruct clipped-triangle barycentrics and perspective-correct attributes, and reuse existing material bindings and GBuffer decoding per mesh/material batch.
- [x] 4.2 Write the existing normal/roughness and diffuse/metallic attachments plus packed linear geometric depth with the established LESS test, empty-pixel discard, Cluster LOD/ID debug behavior, and clean restoration to `None`.
- [x] 4.3 Integrate clear, software dispatch, hardware visibility, conservative per-batch resolve, and indirect/whole-mesh fallbacks into the existing opaque pass with no-clear encoder/pass resumes and no duplicate legacy, PreZ, indirect, or visibility geometry.
- [x] 4.4 Verify mixed legacy and cluster occlusion in both directions, vegetation PreZ/EQUAL foliage, masked alpha-tested fallback, sky, ocean, transparency, SSAO/SSR, and postprocessing against the existing GBuffer/depth contracts.
- [x] 4.5 Add focused semantic fixtures for subpixel and large-cluster coverage, near-plane crossing, two-sided/cull state, equal-depth ties, empty pixels, depth precision, mixed routes, multi-material resolve, and packed-buffer readback.

## 5. Metal controls, packaging, and acceptance

- [x] 5.1 Add persisted default-off visibility enablement, environment/automation overrides, threshold controls, requested-versus-active mode display, and specific fallback reasons through the existing cluster settings and editor debug-view capability checks.
- [x] 5.2 Add frame-associated on-demand software/hardware triangle, raster coverage, resolve batch/pixel, overflow, fallback, and timing statistics without adding normal-frame stalls or uninitialized debug sampling.
- [x] 5.3 Add all software, hardware-visibility, and material-resolve permutations to structured defines, DDC keys, cook enumeration, pak manifests, and Metal native shader resource packaging; test cache invalidation and source-free packaged discovery.
- [x] 5.4 Run tank all-leaf and adaptive near/far comparisons against indirect cluster and legacy paths, checking selected sets, GBuffer/depth/final images, all materials, transforms, route counts, and debug views.
- [x] 5.5 Stress capacity overflow, mixed material fallback, viewport resize, mode toggles, mesh rebuilds, off-screen instances, packet reuse, and resource destruction with render thread disabled/enabled and under AddressSanitizer.
- [x] 5.6 Add a purpose-built dense/subpixel multi-material benchmark and compare indirect versus visibility route counts, resolve work, allocation/bandwidth estimates, available pass timings, and whole-frame time; label CPU versus GPU measurements and tune the route threshold from results.
- [x] 5.7 Run packaged native Metal semantic, image, fallback, and statistics checks without source shaders or host DDC, then perform visual review of tank, dense, masked, transparency, and debug-view captures.

## 6. Vulkan visibility RHI implementation

- [x] 6.1 Query and optionally enable Vulkan 64-bit integer, storage-buffer int64 atomic, fragment store/atomic, indirect-count, and primitive-ID requirements; expose validated fast and 32-bit software-only compatibility modes while preserving legacy device creation and explicit fallback when neither mode works.
- [x] 6.2 Compile and reflect all visibility SPIR-V permutations with packed 64-bit raster types where supported, common 32-bit two-pass rasterization, 32-bit-pair resolve reads, linear-depth varyings, and fragment primitive IDs; verify DDC/cook define parity with Metal and the shared renderer.
- [x] 6.3 Implement Vulkan combined vertex/index/storage buffer usage, descriptor bindings, clear-to-write, compute-to-compute, compute-write, fragment-write, resolve-read, and readback barriers, plus in-flight lifetime retention and no-clear render-pass resumes.
- [x] 6.4 Run the focused Vulkan visibility smoke with validation where supported, proving the 32-bit two-pass winner on MoltenVK and packed compute/fragment atomics plus indexed primitive IDs on capable hosts; otherwise assert and record the precise capability fallback.

## 7. Vulkan integration and host-specific validation

- [x] 7.1 Enable shared routing, packed hardware visibility, material resolve, controls, statistics, and fallback diagnostics on Vulkan, with capability-selected software-only two-pass routing that requires no indirect count on MoltenVK and no engine-side device-name special cases.
- [x] 7.2 Add Vulkan fast and compatibility shader permutations and native resources to cook/pak, and run source-free packaged two-pass visibility on MoltenVK plus explicit fallback tests for missing common requirements.
- [x] 7.3 Run the complete Vulkan-on-macOS two-pass raster fixtures, packed-versus-compatibility readback references where available, tank GBuffer/final-image comparisons, mixed-depth and masked-material tests, debug views, resize/toggle/render-thread checks, and AddressSanitizer lanes; distinguish renderer failures from compatibility-layer or capture-tool failures.
- [x] 7.4 On native Windows Vulkan, run focused 64-bit and 32-bit atomic/primitive-ID smokes and complete semantic, tank, dense, mixed-path, overflow, render-thread, and packaged suites with validation layers enabled.
- [x] 7.5 On native Windows Vulkan, capture and replay the validated visibility path with gfxrecon, inspecting dispatches, indirect material-fallback draws, barriers, active packed or 32-bit depth/identity readback, resolve batches, and final-image parity; when dynamic packed execution fails, accept the 32-bit two-pass capture without requiring another device and record tool failures separately.
- [x] 7.6 Measure native Windows Vulkan indirect versus visibility performance on tank and the dense/subpixel scene, document device/driver and route/resolve statistics, and resolve any native-only correctness or packaging issues.

## 8. Final integration review

- [x] 8.1 Build normal and AddressSanitizer configurations and run the complete native/headless, Metal, available Vulkan/MoltenVK, cook/pak, editor automation, and regression suites with the feature both disabled and enabled.
- [x] 8.2 Document architecture, supported materials, capability fallbacks, packed encoding, 32-bit compatibility semantics and budgets, test commands, native-host lanes, visual results, and measured performance without claiming unrun platforms or unavailable GPU timings.
- [x] 8.3 Review every changed capability scenario, resolve failures or leave only explicit native Windows tasks unchecked, and leave the working tree uncommitted and unpushed for user code review.
