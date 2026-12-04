# add-texture-mesh-streaming tasks

## 1. Async loader and asset backend foundation

- [x] 1.1 Add native regression tests for `AssetLoader` priority ordering, duplicate-request coalescing, active-read flush races, completed-but-unpumped work, queue byte limits, cancellation, and shutdown with an active read.
- [x] 1.2 Refactor `AssetLoader` to one named `AsyncLoading` worker with move-only prioritized requests/results, generation keys, correct inflight accounting, bounded staging/cache usage, and no worker access to scene or entity objects.
- [x] 1.3 Add `AssetBackend::ReadRange` and worker-owned filesystem/pak sessions with independent cursors, immutable mount metadata, canonical resolved paths captured on the game thread, and synchronous range-read equivalents.
- [x] 1.4 Extend the pak writer/index with per-uncompressed-block SHA-1 hashes and a format version bump; retain prior-version whole-entry reads and reject unverified legacy ranged reads clearly.
- [x] 1.5 Implement filesystem and pak ranged reads that touch only required stored bytes/compression blocks, validate ranges and block hashes, and add cross-block, uncompressed, corrupt-block, invalid-range, and sync/async equivalence tests.

## 2. Streaming coordinator, pools, and lifecycle

- [x] 2.1 Extend `EngineOptions`, `Engine.run`, environment/CLI overrides, and validation for streaming enable, shared 512 MiB default, separate 256/256 MiB pools, base texture size, queue/upload limits, hysteresis, and dwell settings.
- [x] 2.2 Implement the game-thread-owned `AssetStreamingManager` record model, explicit residency state machine, canonical request identity, registration generations, stable asset associations, and stale-result disposal.
- [x] 2.3 Implement 64-bit shared/separate pool accounting, reserved in-flight bytes, committed CPU/RHI bytes, base/high-detail split, peak/current reconciliation, deterministic resize behavior, and mandatory-base over-budget handling.
- [x] 2.4 Implement request coalescing, normalized demand priorities, last-visible use, promote/evict hysteresis, dwell/grace periods, deterministic tie-breaking, failure backoff, and cancellation control messages with native unit tests.
- [x] 2.5 Implement game-thread `Pump`, `WaitForIdle`, `FlushStreaming`, pause/resume, force-full-detail, and shutdown semantics covering queued reads, active reads, completions, upload acknowledgments, and deferred releases; cover no-tick CLI consumers explicitly.

## 3. Render resource generations and retirement

- [x] 3.1 Add immutable streamed RHI resource-generation records and eager texture/buffer upload jobs with moved payloads, actual-cost/failure results, and game-thread acknowledgments in both threaded and synchronous render modes.
- [x] 3.2 Retain referenced resource generations in frame/draw snapshots and retire replaced/evicted generations through frame-result barriers plus each backend's GPU-lifetime rules, including Metal command-buffer completion.
- [x] 3.3 Bind render-job admission to streaming upload count/byte allowances, preserve the previous fallback on allocation/upload failure, and add steady-state queue and failed-upload tests.
- [x] 3.4 Extend common RHI texture creation/view/sampler handling for complete resident mip prefixes, valid base/max mip limits, and single-submission multi-level upload; batch Vulkan KTX2 levels to avoid per-mip queue-idle waits.
- [x] 3.5 Invalidate/rebuild cached native texture bindings, including `ClusterRenderer` indirect batches, on texture-generation changes and audit frame/draw caches for unowned raw texture or buffer handles.

## 4. Streamable payload formats and cooking

- [x] 4.1 Extract worker-safe decoded-image and KTX2 payload production from `Texture::CreateFromImage`, leaving path resolution, `Texture` mutation, canonical registration, and RHI submission on the game thread.
- [x] 4.2 Implement KTX2 header/level-index range requests, smallest-first level mapping, mip-prefix byte costs/base-tail metadata, and full-source async decode/mip generation for ordinary images with payload equivalence tests.
- [x] 4.3 Define and test the versioned content-keyed `MSTR_` binary format with aligned independent LOD chunks, integrity/compression metadata, vertex/index layouts, bounds, submesh ranges, and resident-byte costs.
- [x] 4.4 Generate `MSTR_` payloads and serialized descriptors during eligible import/native mesh save, key DDC entries by complete geometry/layout/schema inputs, validate stale/corrupt payloads, and retain legacy inline and editable meshes as pinned compatibility content.
- [x] 4.5 Extend cook manifests with texture mip-prefix metadata and `stream_meshes`, validate/package referenced sidecars, resolve them by content key through `AssetBackend`, and test packaged boot without source models or DDC.

## 5. Texture residency

- [x] 5.1 Split streamed scene texture registration into stable metadata shells and later payload initialization; coalesce material references to the canonical pending texture and preserve immediate-load behavior for tools/editor consumers.
- [x] 5.2 Implement complete low-resolution base textures, distinct content-valid/residency/readiness state, initial placeholder binding, mip-prefix promotion, and sampler-complete replacement generations on OpenGL, Vulkan, and Metal.
- [x] 5.3 Integrate texture completions at the game-thread pump, submit bounded eager batched uploads, consume acknowledgments before publishing readiness, and keep the old generation bound through failure or cancellation.
- [x] 5.4 Implement `ReleaseResidency` for finest-first mip eviction without clearing asset identity/metadata, retain the base tail, defer old RHI storage, account CPU/RHI transitions, and reload promoted levels after eviction.
- [x] 5.5 Add texture tests for base-only scenes, each supported compressed format, ordinary images, incomplete/corrupt levels, over-budget bases, promotion/eviction cycles, path generation reuse, and sampler completeness.

## 6. Mesh LOD residency

- [x] 6.1 Create mesh metadata shells from serialized descriptors, decode independent `MSTR_` LOD chunks on AsyncLoading, and initialize game-owned mesh arrays/material/submesh associations during the pump without calling `Mesh::Serialize` on the worker.
- [x] 6.2 Add desired-LOD versus drawn active-LOD state to `MeshRender`, preserve existing coverage thresholds/debug behavior, request desired tiers, and select the specified resident fallback or skip only a mesh with no ready base.
- [x] 6.3 Eagerly upload streamed vertex/index generations with acknowledgments, preserve the base LOD and material mapping, release evictable high-detail CPU/RHI payloads, and reload them without changing asset identity.
- [x] 6.4 Pin single-LOD, legacy-inline, skinned, procedural, dynamically edited, billboard-only, and unsupported meshes; keep mandatory cluster payloads resident and stream only their whole-mesh fallback.
- [x] 6.5 Feed conservative aggregate demand from instanced rendering and add tests for multi-submesh LODs, instanced promotion, dynamic-edit pinning, base-pending draws, eviction/reload, and scene-unload generations.

## 7. Engine integration and diagnostics

- [x] 7.1 Update scene load so streamed assets register and schedule bases without a full-detail flush, while non-streamed scene/pipeline loads and explicit immediate-load callers retain the existing render-flush guarantee.
- [x] 7.2 Record visible mesh/material texture use, projected coverage, desired LOD/mip, and frame stamps at `DeferredPipeline::ResolveUnit`/`GatherFrame`, including conservative instanced demand and hidden-asset grace handling.
- [x] 7.3 Integrate bounded completion, upload-acknowledgment, accounting, and retirement passes at the existing game-thread `AssetLoader::Pump` seam so newly ready generations are used by the next frame gather.
- [x] 7.4 Add a dedicated Lua streaming test/control table for configuration snapshots, pause/resume, force detail, resize, flush/idle, per-asset residency, and pool/request/eviction/failure counters.
- [x] 7.5 Add editor/debug presentation and Tracy zones/plots for worker reads, game integration, uploads, flush waits, queue depths, resident/reserved/base/peak bytes, promotions, evictions, fallbacks, failures, and stale results.

## 8. Representative scene and automated coverage

- [x] 8.1 Build and save a streaming gallery scene from existing `feature.bin` tank and Sponza content, generate eligible whole-mesh LOD chains/`MSTR_` sidecars, preserve canonical texture paths, and arrange spatial groups that exceed a small test pool.
- [x] 8.2 Add a deterministic camera-tour script with fixed frames and explicit streaming waits at checkpoints, capturing desired/resident detail, fallback use, counters, and converged full-detail reference views.
- [x] 8.3 Add headless tests for initial bases, texture/mesh promotion, shared and separate pools, mandatory over-budget, eviction and reload, hysteresis, duplicate-request coalescing, failure backoff, and scene reload cancellation.
- [x] 8.4 Add loose/pak equivalence, old-pak whole-read compatibility, missing-sidecar legacy meshes, ordinary images, streaming-disabled synchronous loads, immediate flush, and shutdown-with-pending-work coverage.
- [x] 8.5 Register native/Lua/windowed/pak streaming lanes in the test manifests and add an island instancing coalescing run without replacing the focused gallery transition tests.

## 9. Verification, performance, and documentation

- [x] 9.1 Build normal and ASAN configurations and run the native plus headless streaming/regression suites, including existing scene, cook/pak, cluster LOD, and render-thread tests.
- [x] 9.2 Run the gallery on OpenGL, Vulkan, and Metal with render threading on/off; verify no incomplete samplers or empty-buffer draws and compare converged streamed/immediate screenshots with image metrics.
- [x] 9.3 Run constrained-pool camera/reload soaks under ASAN for thousands of frames and verify balanced accounting, bounded mailboxes/deferred releases, clean cancellation, and no worker/scene/RHI data races.
- [x] 9.4 Profile initial load, steady camera motion, and eviction/reload; record memory high-water marks and frame/upload timings, confirm Vulkan uses batched level submission, and check that streaming creates no routine full-render flush.
- [x] 9.5 Verify OpenGL and Vulkan streaming plus pak operation on a Windows host and record results separately from the pending `feature/visibility-buffer` Windows validation.
  - **WINDOWS VERIFIED 2026-12-03:** Windows 11 Debug build, OpenGL 4.6 and Vulkan on AMD Radeon 8060S. Both backends passed the loose gallery and `tests/streaming_pak.sh` tours; all four lanes wrote frame-40 captures with zero read/upload failures.
  - Loose tours finished at 41 requests, 5 promotions, 1 eviction, 160894376 base and 186950216 resident mesh bytes. Pak tours packaged four MSTR payloads and finished at 237 requests, 201 promotions, 79 evictions, 8523552 base and 77247072 resident mesh bytes. Vulkan logged only the layer-manifest registry warning. Artifacts are under `test-artifacts/windows-streaming-2026-12-03/`; this does not validate `feature/visibility-buffer`.
- [x] 9.6 Document configuration, logical-pool accounting and over-budget behavior, `MSTR_`/pak versioning and repackaging, synchronous/editor rules, debug controls, limitations, and the generation-lifetime contract required by the future visibility-buffer merge.
