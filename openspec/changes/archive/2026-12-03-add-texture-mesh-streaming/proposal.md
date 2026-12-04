# add-texture-mesh-streaming

## Why

Texture and mesh assets currently become fully resident regardless of their on-screen contribution, so scene memory grows with total content size instead of the working set. Add priority-driven streaming with bounded memory so larger scenes can load quickly, retain a usable low-detail representation, and move detail in and out as the camera and resource demand change.

## What Changes

- Add a runtime asset streaming service for texture mip levels and whole-mesh LOD tiers, with screen-contribution-based requests, priorities, cancellation of obsolete work, and hysteresis to prevent request/eviction thrashing.
- Keep a small texture mip tail and a coarse mesh representation available as fallbacks. Render the best resident detail while higher-detail data is pending or cannot fit.
- Add a shared texture/mesh streaming memory pool enabled by default, with an optional separately sized texture pool and mesh pool. Pools account for streamed CPU and RHI storage without requiring one physical allocation arena across incompatible resource types.
- Extend the existing async loading worker to perform file/pak reads, decompression, and isolated CPU payload preparation. Transfer immutable results to the game thread through bounded mailboxes; integrate completed assets during a bounded engine-tick pump.
- Marshal RHI creation, mip/LOD upload, replacement, and deferred destruction through the existing render-thread path. The async worker never touches a graphics context, scene, or `EntityManager`.
- Support loose-file and packaged assets, including ranged KTX2 mip reads and independently readable mesh LOD payloads. Preserve a synchronous non-streaming path for tools, immediate-load callers, and compatibility.
- Add streaming configuration, counters, debug views, flush/shutdown controls, and Lua/test hooks for deterministic verification.
- Add a streaming stress scene assembled from existing models and textures, plus automated coverage for loading, fallback, budget pressure, eviction, reload, scene teardown, and packaged operation.
- Keep the implementation independent of `feature/visibility-buffer`; expose residency through existing mesh/texture and RHI interfaces so that branch can consume it without a parallel loader or persistent raw GPU-handle cache.

## Capabilities

### New Capabilities

- `asset-streaming`: Demand-driven texture mip and mesh LOD residency, shared or separate memory budgets, prioritized async requests, game-thread integration, fallback rendering, eviction, observability, and deterministic lifecycle controls.

### Modified Capabilities

- `asset-cooking`: Produce and package stream-addressable texture mip data and mesh LOD payloads with the metadata needed for ranged runtime reads.
- `pak-runtime-loading`: Add ranged reads to the asset backend and extend async loading with immutable worker-to-game-thread payload handoffs for loose and packed assets.
- `pak-packaging`: Add per-block integrity metadata so compressed pak entries can verify ranged reads without reading the whole asset.
- `render-thread`: Define ordering and lifetime rules for streamed resource upload, replacement, readback-independent flushing, and deferred destruction.
- `mesh-lod`: Distinguish desired LOD selection from the best resident LOD used for drawing while higher-detail tiers stream in or remain evicted.

## Impact

- Runtime texture, mesh, material-binding, LOD-selection, scene-load, and engine-tick paths.
- Asset backend, pak decompression, KTX2 loading, native mesh serialization/import, cook manifest, DDC, and package layout.
- Render-thread jobs and all RHI backends through their common resource interfaces; no backend-specific loader is planned.
- Runtime/editor configuration and diagnostics, Lua bindings, headless test scripts, and a new sample streaming scene using existing content.
- `feature/visibility-buffer` remains a separate unmerged effort, including its pending Windows verification. Integration must preserve per-frame resource validity and avoid retaining evicted raw GPU handles.
