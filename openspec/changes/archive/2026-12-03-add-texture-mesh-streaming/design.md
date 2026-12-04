# add-texture-mesh-streaming design

## Context

The engine already has three foundations for this change: an `AssetBackend` abstraction for loose files and paks, a one-worker `AssetLoader` async byte-read path, and a render-thread job/mailbox model that confines graphics work to the GL/RHI-owning thread. Cooked textures are KTX2 files with mip-level indexing, and paks use fixed-size compression blocks. Meshes own whole-mesh LOD chains and select LOD from projected world bounds. `EntityManager` gives textures and meshes canonical path identity.

Those systems currently deliver complete assets. `AssetLoader` is FIFO despite storing priority, has an unbounded byte cache and no request coalescing/cancellation, and its current inflight accounting leaves a flush race (`engine/Fury/AssetLoader.cpp`). Scene texture prefetch immediately flushes, and material deserialization can repeat a same-path texture load before canonical rebinding. Native mesh geometry and recursive LODs are inline in a whole-scene JSON/BIN document, so no existing mesh file or cluster `.clod` payload provides independent whole-mesh LOD reads. KTX2 parsing and ordinary image decode currently mutate `Texture` on the calling thread; `Mesh::Serialize` resolves scene-dependent state and must remain off the worker.

The render thread executes moved jobs before the next frame packet, and frame results provide a retirement fence. Mesh GPU upload is otherwise lazy at first draw. Vulkan currently calls its immediate command path per KTX2 mip, with queue-idle waits, so streamed creation must batch all levels into one backend submission. These are implementation constraints, not reasons to put mutable asset state on the worker.

The new coordinator must therefore bound/coalesce loader work, split worker-safe payload production from game-thread object setup, add mesh sidecars, retain valid fallback generations, and acknowledge eager streamed uploads before marking them ready.

`feature/visibility-buffer` is developed separately and is not part of this change. The integration boundary is the existing texture/mesh/RHI resource contract: every submitted frame retains valid resource generations, and no consumer may cache a raw GPU handle beyond that lifetime. No visibility-buffer implementation is merged or modified here.

## Goals / Non-Goals

**Goals:**

- Bound the resident texture and whole-mesh LOD working set with one shared pool by default or independent pools on request.
- Load a small usable base first, then promote detail from current camera-driven demand without blocking the game thread on routine I/O.
- Keep mutable streaming state on the game thread, disk/CPU preparation on one AsyncLoading thread, and graphics work on the render thread.
- Preserve valid fallback rendering during pending loads, allocation failures, eviction, scene transitions, and shutdown.
- Use the same common-RHI behavior for OpenGL, Vulkan, and Metal and the same asset requests for loose files and paks.
- Make behavior deterministic enough for headless tests, constrained-pool stress runs, ASAN, and visual comparison.

**Non-Goals:**

- Sparse virtual texturing, tile feedback rendering, or partial-material texture residency.
- Cluster-cut streaming, visibility-buffer page streaming, or changes to that branch's draw pipeline.
- Runtime KTX2 transcoding or a new compressed texture codec.
- Streaming skeletal animation, procedural mesh edits, audio, scripts, or general scene-node instantiation.
- A lock-free general-purpose task system or multiple asset worker threads.
- A physically unified GPU allocation arena shared by textures and buffers.
- Removing synchronous loading or requiring all existing assets to be reimported immediately.

## Decisions

### 1. One game-thread-owned streaming coordinator

Add an engine-owned `AssetStreamingManager`, created after the asset backend and render job interfaces are available and before streamed scene assets load. It owns all records indexed by canonical asset identity plus a registration/generation number:

- asset kind, immutable descriptor, and weak public asset association;
- desired and resident mip/LOD ranges;
- request state, last-used frame, demand score, dwell time, and failure backoff;
- committed CPU/RHI byte costs and current RHI generation;
- pending request, completion, upload, and retirement bookkeeping.

The game thread creates stable `Texture` and `Mesh` proxy objects and registers them in `EntityManager` before their full payloads exist. Materials and components retain those normal objects, so streaming never becomes a second asset identity system. Public asset APIs continue to resolve the same canonical object. Resolve paths and coalesce same-path requests on the game thread before submission; material deserialization must reuse the canonical pending texture rather than performing a throwaway load. Read-only streamable payloads are replaced by generation; non-streamable assets bypass residency management.

Texture residency/readiness is distinct from `IsContentValid()`, which denotes valid metadata/format. Add a narrow `ReleaseResidency` operation for evictable RHI/CPU detail rather than using `DeleteBuffer`, which also destroys path, dimensions, format, and encoded source state. Streamable mesh CPU payload ownership is explicit; legacy inline, editor-mutable, Lua-mutable, and procedural meshes stay pinned so existing save/access paths never observe unexpectedly empty arrays.

The coordinator uses only game-thread methods. The worker never receives a `Texture*`, `Mesh*`, `Scene*`, component pointer, callback capturing one, or an `EntityManager` reference. A completion contains a request key and generation, not a destination object pointer. This makes stale-result disposal a map lookup and integer comparison.

Alternative considered: put atomics or mutexes inside every `Texture` and `Mesh` and let worker completions mutate them. Rejected because it spreads synchronization through rendering, serialization, editor code, and destruction, and still does not solve render-frame lifetime.

### 2. Pools are logical resident-byte budgets

Use logical pools over independently allocated RHI resources. `committed_bytes = retained_cpu_bytes + rhi_bytes` for each resident generation. Track staging and in-flight read bytes separately. The shared pool defaults to 512 MiB. Separate mode defaults to 256 MiB for textures and 256 MiB for meshes, preserving the same total default while allowing explicit independent values.

The RHI resource descriptor supplies the byte estimate from actual format, dimensions, mip count, vertex/index count, and backend alignment rules where available. CPU staging is charged to the in-flight allowance until upload completes, then released unless the base CPU copy is intentionally retained. Retained base bytes remain charged. Peak and current counters reconcile against per-resource records in debug/test builds.

A physical shared arena would couple incompatible buffer/texture layouts and backend alignment rules without improving the residency policy. Independent RHI allocations preserve the existing backends and allow deferred destruction. The budget is the portability layer, not the allocator.

Mandatory base data is not an eviction candidate. If bases exceed the configured pool, keep them, report over-budget, and stop promotions. This is preferable to a permanent reload/evict loop or an unrenderable scene.

### 3. Stream texture mip prefixes and whole-mesh LODs

A texture's resident representation is a complete mip prefix ending at 1x1. The non-evictable base is the coarse tail whose largest level is at most 64 pixels by default. Promotion adds one or more finer levels. Eviction removes finest levels first. The RHI wrapper exposes either a newly created complete texture generation or a backend view with matching base/max mip limits; no draw sees an incomplete range.

For backends where allocating full texture storage and merely restricting the sampled range would not save memory, create a replacement complete texture at the resident resolution. Retain the small base CPU payload so coarser levels can populate the replacement without rereading them. Charge transient old/new overlap to the upload allowance. Batch rapid promotions where possible to avoid repeated creation. Upload every level of a new KTX2 generation in one RHI job and one Vulkan immediate-command submission; do not repeat the existing per-mip queue-idle path for each streamed level.

A mesh streams whole LOD geometry chunks. Its coarsest LOD is base; thresholds, billboard flags, submesh ranges, and material assignments remain serialized on the mesh. `MeshRender` computes `desired_lod` exactly as before. Its existing active-LOD accessor reports the resident fallback actually drawn, while a new desired-LOD accessor supports diagnostics and requests. Prefer the desired tier, then the nearest coarser resident tier, then the finest valid base-capable tier. Skip only the draw whose base has never become ready.

Single-LOD meshes have a non-evictable LOD 0 base. Skinned, procedural, dynamically edited, and unsupported meshes remain non-evictable. Cluster payloads stay mandatory and fully resident; this change streams their whole-mesh fallback, not cluster cuts.

Alternatives considered: sparse texture tiles and per-cluster geometry pages offer finer granularity but require shader feedback, page tables, draw-pipeline changes, and direct collision with visibility-buffer work. Whole mips and LODs deliver the requested bounded-memory behavior through existing material and mesh interfaces.

### 4. Reuse one AsyncLoading thread with isolated backend sessions

Extend the existing async loader rather than adding another worker pool. Name its thread `AsyncLoading`. It owns a priority request queue, a local in-flight request, scratch/decompression buffers, and a worker-specific asset-backend session. Replace FIFO selection with priority/sequence ordering, coalesce identical active reads, and remove the unbounded full-byte cache from the streaming path. Keep any small synchronous prefetch cache explicitly bounded. Fix inflight accounting so a request is counted before it can leave the queue; `Flush()` must cover queued, active, completed-but-unpumped, and upload-acknowledged work with no pop/increment gap.

A worker session contains an immutable pak index snapshot or mount reference whose lifetime is fixed until shutdown, plus its own file handle/cursor. Loose-file sessions copy the resolved root path. Mount/unmount changes occur while the worker is drained and joined or before a new session starts. No file cursor or mutable backend map is shared with game-thread synchronous reads.

The game-to-worker mailbox carries move-only request records:

- canonical path and requested uncompressed range;
- request key, registration generation, and requested detail;
- priority and submission sequence;
- payload kind and immutable decode parameters.

The worker performs only seek/read, block decompression and verification, KTX2 header/level extraction, ordinary image decode where thread-safe, and mesh chunk decoding into plain arrays. It returns a move-only success payload or error record. No result contains an RHI handle or scene pointer.

The completion mailbox is bounded by request count and payload bytes. The game stops scheduling lower-priority requests at either limit instead of blocking the frame. Mailboxes may use a small internal mutex or atomic ring; this is the only required synchronization and protects queue nodes, not asset state. Cancellation is a game-to-worker control message that prevents work not yet started. Generation checks at integration are authoritative, so cancellation latency cannot corrupt a replacement.

Alternatives considered: a thread per asset, synchronous worker callbacks, or shared cancellation flags in each asset. Rejected because they create unbounded concurrency, reentrancy, or shared mutable state without improving throughput for this initial single-worker design.

### 5. Engine tick performs demand, integration, and commit in defined phases

Use the existing frame gather and end-of-loop pump as two game-thread phases:

1. During `DeferredPipeline::ResolveUnit`/`GatherFrame`, record visible texture/mesh use, projected coverage, desired detail, and the frame index. Compute demand, evict for committed pressure, and enqueue reads within queue allowances. Use conservative aggregate demand for instanced units whose final per-instance LOD is render-side.
2. Build the render snapshot from the stable resource-generation table and submit the frame. A fallback generation remains bound while requested detail is pending.
3. At the existing post-frame `AssetLoader::Pump` seam, consume upload acknowledgments and a bounded count/byte allowance of worker completions. Validate plain payloads, initialize game-owned `Texture`/`Mesh` state, and submit bounded eager RHI creation/upload jobs with moved payloads. Those jobs execute before the next frame packet; integrated results become drawable in the next gather.
4. Consume completed retirements and update accounting before the next demand pass.

This preserves the current engine loop while ensuring all post-read object setup happens on the game thread and no worker completion executes arbitrary engine callbacks. `fury exec` and other no-tick consumers must call an explicit pump/flush or use synchronous mode; they must not wait on a pump that their execution path never runs.

A new generation becomes drawable only when its upload job is ordered before the referencing frame. Pending/failed generations leave the prior fallback bound. The render thread returns compact acknowledgments with request key/generation and actual byte cost or failure; it does not call asset methods.

An explicit `FlushStreaming` is the synchronization exception. Called on the game thread, it freezes new demand, drains accepted reads and completions, pumps until a target request set is ready, and flushes associated render jobs when immediate full residency is required. Scene load for an immediate-load caller, deterministic tests, and teardown can use it. Routine scene streaming and eviction never perform a full render flush.

### 6. Generations and render retirement provide lifetime safety without data locks

Each successful upload publishes an immutable resource generation into the game-owned table. A frame snapshot copies shared ownership of the exact RHI resource records it uses. The render thread retains those records through command encoding and backend submission. Replacement or eviction unlinks the generation from future snapshots and places it on a render retirement queue.

Retirement becomes eligible only after all referencing render frames have completed. Metal additionally waits for the GPU command-buffer fence before destroying or reusing storage; Vulkan and OpenGL follow their common-RHI destruction rules. Deferred-release depth is bounded by the one-frame render overlap plus backend GPU retention, not by total asset history.

The current cluster indirect path and any future visibility-buffer draw cache must use the same resource records or an equivalent per-frame residency token. `ClusterRenderer` native texture binding captures are invalidated/rebuilt when a material's texture generation changes. Persistent visible-item IDs and draw-command caches may retain asset identity/generation keys for invalidation, but not an unowned raw handle after eviction.

Alternative considered: flush rendering on every mip or LOD replacement. Rejected because it serializes game and GPU work during camera motion. Deferred immutable generations restrict waits to explicit immediate-load and teardown operations.

### 7. Asset formats expose ranges without requiring runtime scene decoding

For cooked KTX2 textures, parse the header and level index first, then issue uncompressed byte-range requests for the required levels. The worker handles KTX2 smallest-first file order and the runtime maps it to the RHI-required order. Whole-file supercompression remains unsupported for streamed levels. PNG/JPG and other ordinary images can use a full-file async read/decode followed by CPU mip generation; their high-detail payload can be evicted and rebuilt, but their disk reads are not partial.

For mesh LODs, add a versioned `MSTR_` payload generated on import/native save for eligible chains. One content-keyed binary artifact contains a compact descriptor and aligned, independently readable LOD chunks. Each chunk carries its own compression/integrity metadata and expands to position/normal/tangent/UV/color/skin-ineligibility-aware layouts actually supported by the whole-mesh path. The descriptor carries bounds, submesh ranges, and resident sizes so demand and budgeting need no geometry decode.

The original native mesh data and thresholds remain the synchronous compatibility source. The stream descriptor references the `MSTR_` content key. Existing assets without descriptors load synchronously or asynchronously as non-evictable whole meshes; saving/reimporting an eligible chain opts it into streaming. The streaming test scene is saved with descriptors, so it exercises real partial reads rather than repeated whole-mesh loads.

Cook records KTX2 mip-prefix metadata and includes validated `MSTR_` artifacts in `stream_meshes`, following the existing content-keyed cluster-artifact pattern. Package stores these as normal canonical entries. Missing optional descriptors do not make old content invalid; a descriptor that claims a payload but fails validation is reported and is not treated as streamable.

Alternative considered: repeatedly read and parse the entire native mesh for one LOD. Rejected for the test scene and packaged runtime because it makes eviction/reload I/O grow with total mesh size and exercises no real ranged mesh path. It remains only the compatibility fallback for content without a descriptor.

### 8. Pak block hashes make partial reads verifiable

Bump the pak format to record a SHA-1 for each uncompressed compression block in addition to the whole-entry hash. A range read locates the intersecting blocks, reads their compressed extents, verifies each block hash, decompresses only those blocks, and returns the requested slice. Uncompressed entries can seek directly; the index hash and whole-entry read behavior remain unchanged.

A supported previous pak version can still serve verified whole-entry compatibility reads. A ranged request against an entry without block hashes fails with a repackage-required error; the streaming loader can choose the documented whole-asset non-evictable fallback for that scene rather than accept unverified bytes. Repackaging produces stream-capable paks without changing scene files.

Alternative considered: read and hash the whole entry for every mip request. Rejected because it defeats partial I/O and creates large transient buffers. Omitting verification was also rejected because it silently weakens the pak integrity contract.

### 9. Eviction uses normalized demand, recency, and hysteresis

Maintain a demand score in a normalized range from projected contribution, visibility, current mip/LOD deficit, and material/mesh usage. Requests gain a boost for visible assets approaching the desired detail and for missing base data. Eviction candidates are non-base levels with low current demand, older last-visible frame, and expired minimum dwell. Remove one detail step at a time until the request fits, with a bounded candidate scan.

Use separate promote and evict thresholds and a dwell interval to avoid oscillation. Hidden assets use a grace period before eviction. In-flight requests are not counted as committed capacity until integration, but their reserved estimated bytes limit further admissions so a burst cannot oversubscribe the pool unpredictably. Reservations are game-thread accounting only and are released on completion, cancellation, or stale disposal.

Shared mode compares normalized candidates across both types. Separate mode applies identical logic independently and never borrows capacity. Forced small-pool test controls expose deterministic ordering; ties break by last-used frame, then canonical asset key and descending detail index.

### 10. Diagnostics and verification are part of the runtime contract

Expose current/peak/base/reserved/resident bytes per pool, queue depths, actual RHI costs, request latency, per-asset desired/resident detail, fallback state, failure/backoff, and eviction reason. Add Tracy zones for `AsyncLoading.Read`, `Streaming.Integrate`, `Streaming.Upload`, `Streaming.Flush`, and retirement waits. Add a compact editor/debug panel and Lua test API for configuration snapshots, forcing demand/full detail, pausing scheduling, flushing, and reading counters. Configuration changes that resize pools occur on the game thread; reducing a pool triggers ordinary deferred eviction rather than synchronous destruction.

Build a deterministic gallery/alley scene from existing `feature.bin` tank content and Sponza textured architecture, using `Importer.MergeInto` or the existing scene conversion path rather than authoring replacement models. Generate/save LOD chains and `MSTR_` payloads where needed, arrange unique assets in spatial groups, and drive a camera tour that repeatedly enters and leaves groups. Keep an island instancing run as a secondary coalescing/aggregate-demand test. Use small pools to guarantee pressure without requiring a huge test asset set. Verify counters and actual selected LOD/mip state headlessly, run both render-thread modes, and compare converged screenshots by image metrics because PNG bytes are not deterministic.

## Risks / Trade-offs

- **Whole-asset granularity can pop visibly** -> Load a base first, use hysteresis and priority boosts, expose pending/fallback diagnostics, and verify the camera tour visually. Finer-grained virtual texturing is deliberately deferred.
- **Texture recreation temporarily overlaps old and new storage** -> Charge staging separately, bound upload bytes, coalesce rapid promotions, and defer old-generation destruction safely.
- **Base-heavy scenes can exceed small pools** -> Permit reported base over-budget rather than destroying fallbacks; tests distinguish mandatory over-budget from leaked high detail.
- **Approximate RHI sizes can diverge from driver allocation** -> Use backend-provided alignment/cost helpers where available, label the budget as logical, and reconcile against resource descriptors rather than claiming exact process RSS.
- **Stale completions after scene/path changes can target the wrong asset** -> Key by canonical identity plus registration generation and discard at the game-thread pump; never embed destination pointers in requests.
- **Render snapshots or draw caches can outlive an evicted resource** -> Retain immutable generation records per frame, retire after frame/GPU completion, and audit visibility-buffer integration at merge time.
- **Pak and mesh format additions can break old deployments** -> Version both formats, keep whole-read/synchronous compatibility paths, do not rewrite source scenes during cook, and test old-content loading.
- **A single worker can saturate under many requests** -> Bound queues, prioritize visible demand, instrument latency, and keep the request protocol independent so worker count can be increased later without changing asset ownership.
- **Game-thread decode or integration can create frame spikes** -> Move plain-data decoding to AsyncLoading, cap completion count/bytes per tick, and keep only final asset registration and RHI submission on the game thread.
- **Editor operations expect immediate editable data** -> Mark procedural/edited assets non-evictable and use synchronous/full-detail flush for import, mesh editing, serialization, thumbnails, and other immediate-read consumers.
- **Shared logical accounting can be mistaken for a hard process-memory cap** -> Document that read staging, driver overhead, non-streamable assets, and mandatory base over-budget are tracked separately.

## Migration Plan

1. Introduce the streaming coordinator, configuration, request protocol, counters, and synchronous fallback behind the runtime enable switch. Keep full-detail load as the compatibility path while bring-up tests validate ownership.
2. Add KTX2 ranged reads and texture base/promotion/eviction. Existing ordinary image files continue through full-source async decode.
3. Add `MSTR_` generation to import/native save and generate LOD chains for the dedicated test scene. Old meshes without descriptors remain non-evictable and require no immediate migration.
4. Add `stream_meshes` cook metadata, pak block hashes, and a pak version bump. Retain whole-entry support for the prior pak version; repackage content to enable verified partial reads.
5. Enable camera-driven promotion/eviction and the shared default pool after loose/pak, threaded/single-threaded, and shutdown tests pass. Enable the checked-in stress scene in automated coverage.
6. Roll back runtime behavior by disabling streaming, which ignores optional descriptors and restores full synchronous loads. Source scenes remain usable. Deployments that must run an older engine must retain their prior pak, because an older reader cannot mount the new pak version.

No source asset is destructively rewritten by cook or package. Import/native save adds derived streaming artifacts and descriptors only for eligible content.

## Open Questions

No blocking architectural questions remain. Initial pool sizes, the 64-pixel texture base cap, hysteresis/dwell values, and per-frame integration allowances are tuning defaults to validate on the stress scene and existing island/tank scenes. Texture demand initially uses visible material bindings and projected geometry coverage; more accurate per-UV texel-density estimation can be added later without changing the request or ownership protocol.
