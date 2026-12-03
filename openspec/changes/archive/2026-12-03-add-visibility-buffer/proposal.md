## Why

GPU cluster LOD can select dense geometry at cluster granularity, but it still submits every selected cluster through hardware rasterization into the full deferred GBuffer. Subpixel triangles waste hardware rasterizer work and the wide GBuffer repeats material output bandwidth that a compact visibility representation can defer until one shading pass per covered pixel.

## What Changes

- Add an opt-in visibility-buffer path for eligible unmasked opaque static cluster-LOD meshes, with compute-based small-triangle rasterization, depth-tested visibility records, and a full-screen material resolve that reconstructs the existing deferred shading inputs.
- Extend the existing deferred pipeline rather than introduce an unrelated lighting pipeline: reuse cluster selection and culling, replace eligible cluster GBuffer submission when visibility mode is active, and keep the established lighting, sky, transparency, and postprocessing stages downstream.
- Preserve the current indirect cluster GBuffer renderer and whole-mesh renderer as explicit fallbacks for unsupported content, disabled visibility mode, insufficient device capabilities, and resource-budget exhaustion.
- Add the backend-neutral RHI operations, shader support, synchronization, and capability reporting required for software rasterization and visibility resolve.
- Implement and validate native Metal first using native MSL 64-bit atomic raster writers; a direct Apple M4 Pro compute/fragment probe passes. Implement Vulkan with a packed 64-bit native path and a 32-bit two-pass software-only compatibility path for MoltenVK.
- Run the Vulkan-on-macOS compatibility path and all available validation, with native Windows Vulkan validation for 64-bit feature probes, the validated 32-bit compatibility fallback, capture/replay, and performance that the compatibility layer cannot establish.
- Extend cluster debug views, statistics, automation, cook/pak shader coverage, and performance comparisons for visibility mode without changing the cluster asset format or adding runtime asset generation.

## Capabilities

### New Capabilities

- `visibility-buffer-rendering`: Opt-in software-rasterized cluster visibility, compact per-pixel geometry identity, deferred material reconstruction, integration with the existing renderer, and deterministic fallback.

### Modified Capabilities

- `gpu-cluster-rendering`: Allow selected opaque clusters to feed either indirect GBuffer draws or the visibility path while preserving selection, culling, batching, budget, and no-duplication contracts.
- `cluster-lod-debugging`: Expose visibility activation, fallback reasons, raster/shading statistics, and visibility-aware debug output through the existing controls and automation.
- `rhi-abstraction`: Add backend-neutral atomic visibility storage, texture/buffer access, barriers, and capability queries needed by software rasterization and resolve.
- `rhi-backend-metal`: Implement and validate the native Metal visibility operations, shader compilation, synchronization, and resource lifetime behavior.
- `rhi-backend-vulkan`: Implement and validate the Vulkan visibility operations, including explicit MoltenVK capability handling and native-host acceptance requirements.

## Impact

- Deferred geometry submission, cluster visible-record consumption, material/GBuffer decoding, frame-packet snapshots, render-thread resource ownership, and render-target lifetime management.
- RHI buffer/texture and command-list APIs, backend capabilities, Metal and Vulkan synchronization, shader cross-compilation/reflection, DDC keys, cook manifests, and pak shader discovery.
- Cluster viewport settings, debug views, asynchronous statistics, Lua/headless automation, tank and dense-mesh performance samples, and native Windows Vulkan validation.
- No new runtime dependency or cluster-LOD asset migration is planned. Existing scenes and materials remain valid; visibility rendering is opt-in and capability-gated.
- Implementation will remain uncommitted for user code review. No commit or push is part of this change.
