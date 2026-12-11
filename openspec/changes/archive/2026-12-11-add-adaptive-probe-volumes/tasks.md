## 1. Baseline and shared math

- [x] 1.1 Build the current merged master in `build/` and `build-asan/`, run the existing macOS headless smoke plus streaming and visibility validation lanes, and record any pre-existing failures before adding probe code.
- [x] 1.2 Add the explicitly listed probe source files to the engine/editor CMake targets and register a native `ProbeVolumeTests` executable following the existing lightweight test pattern.
- [x] 1.3 Implement the shared CPU `SH9` basis, projection, cosine-convolved `E/pi` evaluation, scalar visibility evaluation, and matching GLSL include; verify constant, directional, basis-order, coordinate-axis, finite-output, and CPU/GPU golden vectors in native/shader fixtures.

## 2. Full-detail geometry and adaptive placement

- [x] 2.1 Implement whole-scene bake snapshot gathering with full-detail force/flush, immutable world-space triangles, material diffuse/emissive records, all enabled baked lights, stable source IDs, and content fingerprints; exclude dynamic, transparent, editor-only, sky, water, particle, and wind-deformed content.
- [x] 2.2 Add a headless streaming regression that bakes an equivalent low-residency and full-residency fixture and proves identical source geometry, fingerprints, placement, and probe hashes without changing runtime pool budgets.
- [x] 2.3 Implement the deterministic triangle BVH with closest-hit and any-hit queries, stable split/leaf ordering, world-transform normal handling, and ray epsilon; compare randomized rays and transformed fixtures against brute force.
- [x] 2.4 Implement factor-of-three nested 4x4x4 brick placement from the geometry score, world-space fitted bounds, global integer probe keys, unique-probe deduplication, and deterministic level/brick ordering.
- [x] 2.5 Add placement fixtures for dense-versus-empty regions, min/max spacing, coincident boundaries, transformed volume bounds, worker-count independence, and preview/bake identity.
- [x] 2.6 Implement dense fine-cell indirection generation, level-aligned brick-origin reconstruction, deterministic 3D atlas tile packing, and preflight byte/dimension/count limits with actionable errors; test CPU lookup against direct brick traversal.

## 3. Probe asset and scene component

- [x] 3.1 Implement the versioned little-endian `.apv` schema, float32 SH/validity/sky payloads, deterministic tables, source/payload hashes, strict overflow/offset/index/version validation, and native round-trip/truncation/corruption tests.
- [x] 3.2 Implement complete temporary-file writes, flush, atomic rename, and failure/cancellation tests proving a previous valid asset is never truncated.
- [x] 3.3 Add `ProbeVolumeAsset` with canonical path identity, `AssetBackend` loose/pak loading, headless CPU ownership, `EntityManager` caching, strict diagnostics, and no RHI requirement during scene load.
- [x] 3.4 Add the registered `AdaptiveProbeVolume` component with all specified persistent fields, defaults in engine units, load/save/clone behavior, typed path reference, runtime-state reset, and deterministic overlap priority.
- [x] 3.5 Update the exact component-registry fixture and add JSON/BIN round-trip, clone, legacy-scene, missing/corrupt-asset, cook-reference, and `MergeInto` asset-transfer tests.
- [x] 3.6 Implement relevant-input fingerprint/staleness tracking for geometry, transforms, materials, lights, placement, and quality while excluding cameras/debug settings; test stale rendering diagnostics and missing/corrupt fail-closed behavior.
- [x] 3.7 Add the minimal Lua component getter and asset status/hash/count bindings needed for semantic scene and bake tests.

## 4. Deterministic CPU baker

- [x] 4.1 Implement `ProbeBakeJob` Prepare/Run/Integrate/Cancel states with bounded workers, atomic progress/cancellation, main-thread completion, immutable worker inputs, and preservation of the previous generation on failure.
- [x] 4.2 Implement seeded uniform-sphere probe sampling, next-event directional/point/spot lighting, albedo/emission, visibility rays, configurable multi-bounce diffuse tracing, and static RGB SH9 accumulation with sky radiance excluded.
- [x] 4.3 Add analytic constant-environment, direct-shadow, colored two-bounce, emissive, light-falloff/cone, and worker-independent bit-hash bake fixtures.
- [x] 4.4 Implement conservative probe validity classification and independent scalar SH9 sky-visibility tracing; add inside-wall, open-mesh, fully occluded, unoccluded, and NaN/degenerate-input fixtures.
- [x] 4.5 Implement deterministic same-level dilation that preserves original validity and valid probes, followed by coarse-to-fine static/visibility/validity boundary initialization; test leak reduction and shared-face continuity.
- [x] 4.6 Integrate placement, tracing, dilation, seam processing, statistics, strict validation, and atomic publication into one completed bake, excluding timing/thread metadata from the deterministic file.

## 5. Headless bake command

- [x] 5.1 Add `furye-cli bake-probes` parsing for scene, optional unique volume, single-volume output, samples, bounces, and jobs, with help, validation, progress/statistics, and conventional exit codes.
- [x] 5.2 Run the command without a display or RHI device over all enabled volumes and one selected volume; test absent/ambiguous/disabled selections, invalid arguments, cancellation, and write failures without asset damage.
- [x] 5.3 Prove one-worker/multi-worker and CLI/in-process identical-input bakes produce identical asset hashes and placement statistics.

## 6. GPU probe resources and deferred sampling

- [x] 6.1 Implement immutable probe GPU generations with seven static RGBA16F 3D atlases, three sky atlases, RGBA32F indirection, float32-to-float16 upload, dummy bindings, and RHI-only lifetime management.
- [x] 6.2 Snapshot volume layout, selection rank, settings, debug mode, and retained asset generations into `FramePacket`; implement upload/replacement/retirement without render-thread component access or stale native handles.
- [x] 6.3 Implement shader world-position/normal reconstruction, fine-cell lookup, atlas trilinear sampling, original-validity detection, three normal-offset retries, eight-corner renormalized quality fallback, coarse/ambient fallback, and deterministic volume-overlap behavior.
- [x] 6.4 Add `pass_probe_volume` and `hdr_probe` between direct lighting and PBR combine, including reverse-winner-order volume draws, sky-pixel rejection, and the fixed 14-sampler binding contract.
- [x] 6.5 Extend `PbrCombine` with the probe gate/marker and exactly-once diffuse albedo composition while preserving direct/specular/emissive terms, no-volume HDR output, and the unchanged LDR Lambert pipeline.
- [x] 6.6 Add focused shader/render fixtures for exact probe positions, partition of unity, invalid/all-invalid cells, thin walls, level transitions, volume overlap, outside-bounds fallback, and static/dynamic receiver agreement.
- [x] 6.7 Compile and execute the probe path on available OpenGL, Metal, and Vulkan backends, registering every pipeline/runtime shader permutation for DDC/cook and checking sampler binding and cross-compiled reflection.
- [x] 6.8 Validate ordinary, indirect-cluster, and eligible visibility-resolved receivers against the same probe reference in a small supported cluster/tank fixture; do not rely on Sponza activating visibility mode.

## 7. Dynamic sky occlusion

- [x] 7.1 Add the 7x1 ambient-SH target and fixed-direction GPU projection from the existing sky-view LUT after its update, excluding discs/clouds and avoiding CPU readback; gate generation on a valid sky-occlusion consumer and relevant sky dirtiness.
- [x] 7.2 Bind ambient SH or constant-ambient fallback in the probe pass and combine interpolated static indirect with scalar sky visibility without double-counting sky radiance.
- [x] 7.3 Validate CPU/GPU ambient SH agreement, unoccluded ambient identity, covered-region attenuation, steady-state reuse, noon/sunset changes with one unchanged asset, and explicit stale behavior for changed sun/punctual bounce lighting.

## 8. Editor workflow and debugging

- [x] 8.1 Add the `AdaptiveProbeVolume` inspector with every persistent field, fit bounds, placement preview, bake/cancel, progress, deterministic counts, elapsed time, asset path, stale/error state, and scene-dirty integration.
- [x] 8.2 Add editor-only bounds, brick-level, probe SH, original/dilated validity, and sky-visibility visualization, plus probe-pass level/validity/retry/weight debug modes and a none state.
- [x] 8.3 Add injected editor UI tests for inspector edits, preview/bake count agreement, cancellation preserving the old asset, stale/error display, dirty save/reopen, and debug-mode cleanup.

## 9. Cook, package, and isolated runtime

- [x] 9.1 Add `.apv` passthrough discovery, header/payload validation, source/content hash and schema/baker metadata, stale reporting, missing/corrupt failure, and probe/ambient shader DDC coverage to cook.
- [x] 9.2 Extend the staged pak integration test with a probe scene, rebaked-content replacement, unrelated DDC cache hits, missing-artifact failure, and no partial pak on failure.
- [x] 9.3 Boot the packaged probe scene with loose assets and host DDC absent; assert validated probe generation, active shader path, and probe-lit output equivalent to the loose run.

## 10. Sponza showcase

- [x] 10.1 Create a reproducible `Projects/sponza_gi/` setup that imports the canonical Sponza BIN once, configures HDR PBR, direct shadows/lights, atmosphere, fitted probe bounds/settings, and named open/covered/seam/thin-wall cameras without maintaining another source model.
- [x] 10.2 Generate the Sponza probe asset through the documented CLI workflow, inspect memory/placement/validity/bake statistics, tune only versioned quality thresholds and sample settings, and retain the rebuildable asset at its stable scene-relative path.
- [x] 10.3 Add deterministic Sponza semantic and capture scenarios for probe on/off, static/dynamic receivers, brick/validity/seam inspection, and noon/sunset with one unchanged asset hash; label the sky-only limitation of stale directional bounce.
- [x] 10.4 Document source generation, headless bake, render/capture, cook/package, memory-budget, stale-rebake, and sky-occlusion commands in the sample and examples documentation while keeping island and tank entry points intact.

## 11. Final verification and review

- [x] 11.1 Run the complete native and headless Lua suites, including registry, round-trip, streaming, baker, CLI, cook, and pak tests, and fix or explicitly classify every regression against the recorded baseline.
- [x] 11.2 Run probe-on/off and backend render comparisons with render thread enabled and disabled, recording semantic mode assertions, image tolerances, atlas/indirection memory, bake time, probe pass cost, and fallback counts.
- [x] 11.3 Run the ASAN suite plus rebake/replace/toggle/resize/pak lifetime scenarios and available backend validation; resolve all probe-related memory, race, and GPU errors.
- [x] 11.4 Run native Windows build/bake/render/pak validation when a host is available, otherwise record it as the remaining host-specific acceptance item and do not substitute MoltenVK evidence.
- [x] 11.5 Request user visual review of the Sponza open/covered/leak and noon/sunset captures, then run `openspec validate add-adaptive-probe-volumes --strict` and `openspec status --change add-adaptive-probe-volumes` for final review.
- [x] 11.6 Profile and optimize GI Probe SH, original/dilated validity, and sky-visibility debug views, including per-frame lookup, upload, and draw overhead, with before/after timings and correctness captures.
