# asset-streaming Specification

## Purpose

Demand-driven texture mip and mesh LOD residency for streamed assets: shared or separate memory budgets, prioritized asynchronous requests, game-thread integration, fallback rendering, eviction and reload, observability counters, and deterministic lifecycle controls.

## Requirements

### Requirement: Runtime texture and mesh streaming SHALL be configurable and use one shared pool by default

The runtime SHALL enable asset streaming by default for eligible textures and whole-mesh LOD chains. Configuration SHALL provide an enable switch, a shared pool size defaulting to 512 MiB, and a separate-pool switch defaulting to off. When separate pools are enabled, the texture and mesh pools SHALL default to 256 MiB each and SHALL accept independent sizes. Explicit sizes SHALL be in MiB and validated before the async worker starts. Streaming-disabled operation SHALL preserve synchronous full-detail loading semantics.

#### Scenario: Default configuration shares one budget

- **WHEN** a scene starts with streaming enabled and no pool overrides
- **THEN** texture and mesh residency consume one 512 MiB budget
- **AND** texture and mesh requests compete for the same eviction candidates

#### Scenario: Separate pools preserve independent budgets

- **WHEN** separate pools are enabled with a 128 MiB texture pool and a 64 MiB mesh pool
- **THEN** texture residency is constrained by 128 MiB and mesh residency by 64 MiB
- **AND** unused texture capacity cannot be consumed by mesh data

#### Scenario: Streaming disabled retains immediate loading

- **WHEN** streaming is disabled before scene load
- **THEN** eligible assets load their full mip and LOD data through the synchronous path
- **AND** no AsyncLoading request is required for those assets

### Requirement: Streaming pools SHALL account for committed resident bytes and bound transient work

Each streamed allocation SHALL record its CPU and RHI storage costs using the dimensions, format, vertex/index layout, and payload metadata used for creation. Committed resident bytes SHALL count against the applicable pool. In-flight reads and upload staging SHALL have separate configurable byte and request limits so transient data cannot grow without bound. Pool accounting SHALL be updated at commit, replacement, eviction, and destruction, with no double counting of a retained base payload.

#### Scenario: Replacement accounting is balanced

- **WHEN** a texture with a 16 MiB resident mip prefix replaces it with a 64 MiB prefix
- **THEN** the 16 MiB allocation is retired and the 64 MiB allocation is committed once
- **AND** repeated idle frames do not increase accounted bytes

#### Scenario: Slow storage cannot grow an unlimited queue

- **WHEN** requested work reaches the in-flight byte or request limit
- **THEN** new lower-priority work remains unscheduled
- **AND** completed work frees capacity for a later scheduling pass

### Requirement: Every streamable asset SHALL have a stable low-detail base representation

A streamable texture SHALL retain a small mip tail sufficient to form a complete low-resolution texture. A streamable mesh with multiple LODs SHALL retain its coarsest whole-mesh LOD as its base. A single-LOD mesh SHALL treat LOD 0 as its non-evictable base. Base payloads SHALL count against pool usage but SHALL NOT be selected for ordinary budget eviction. If mandatory base data alone exceeds a pool, the base SHALL remain usable, the pool SHALL report over-budget, and additional detail requests SHALL be deferred.

#### Scenario: High detail is evicted but the asset remains renderable

- **WHEN** budget pressure evicts every non-base texture mip and mesh LOD for an asset
- **THEN** the texture still samples its complete low-resolution mip tail
- **AND** the mesh still draws its base LOD

#### Scenario: Mandatory base exceeds a small test pool

- **WHEN** a pool is configured smaller than the mandatory base working set
- **THEN** diagnostics report the over-budget state
- **AND** the engine does not enter an evict/reload loop or destroy the last fallback

### Requirement: Scene loading SHALL separate asset metadata registration from streamed payload residency

Scene loading SHALL resolve canonical asset paths and create stable texture/mesh metadata objects and material/component bindings on the game thread before submitting stream requests. With demand streaming enabled, scene loading SHALL schedule base payloads without flushing every high-detail request; initial draws SHALL use engine placeholders or skip geometry until a valid base is committed. Same-path textures referenced by multiple materials SHALL share one canonical object and one coalesced active request. Immediate-load callers SHALL use the explicit streaming flush or the synchronous path. Legacy inline or editable meshes without streaming descriptors SHALL retain complete CPU data for serialization and mutation.

#### Scenario: Streamed scene load does not wait for full detail

- **WHEN** a scene containing eligible mip chains and mesh LOD sidecars loads with demand streaming enabled
- **THEN** its stable asset objects and bindings are registered on the game thread
- **AND** base requests are scheduled without waiting for all finest mips and LODs

#### Scenario: Shared material texture loads once

- **WHEN** several materials reference the same canonical texture during a streamed scene load
- **THEN** all materials bind the same texture object
- **AND** the loader coalesces their initial base request instead of performing throwaway per-material reads

#### Scenario: Immediate headless consumer retains complete data

- **WHEN** a cook, serialization, mesh-edit, or `fury exec` consumer requests immediate loading
- **THEN** the synchronous path or explicit pump/flush produces complete required CPU payloads before the consumer proceeds

### Requirement: Streaming demand SHALL be prioritized from current frame contribution

The game thread SHALL derive texture and mesh demand from visible render use, camera distance or projected coverage, texture sampling scale where available, and current residency. Higher-detail requests for near or high-coverage assets SHALL precede distant and low-coverage work. Demand updates SHALL use separate request and eviction thresholds plus a minimum residency dwell time to avoid oscillation. Requests for assets hidden beyond a configurable grace period SHALL lose priority and become eviction candidates before visible assets.

#### Scenario: Near detail wins over far detail

- **WHEN** one asset covers a large portion of the viewport and another is distant while capacity permits one request
- **THEN** the high-coverage asset's next detail level is scheduled first

#### Scenario: Camera motion does not thrash residency

- **WHEN** projected demand briefly crosses a detail threshold and returns within the configured hysteresis band
- **THEN** no repeated load and eviction cycle is issued for that crossing

### Requirement: The game thread SHALL own streaming state and integrate completions during engine tick

All request records, asset generations, residency sets, usage timestamps, and pool accounting SHALL be owned by the game thread. Native AsyncLoading workers SHALL receive move-only request descriptions and return move-only byte or CPU-payload results through bounded mailboxes. Workers SHALL NOT access scenes, entities, materials, render objects, or graphics APIs. Browser builds SHALL execute the same immutable request/job function inline or through a bounded cooperative pump on the game thread, returning results through the same completion/mailbox semantics. A bounded streaming tick SHALL integrate completed CPU payloads, register or update assets, enqueue RHI work, and consume upload acknowledgments before the render snapshot for that frame is built. Ordinary browser frames SHALL enforce count/byte allowances; explicit flush operations MAY drain accepted work to completion.

#### Scenario: Worker completion becomes visible through a later tick

- **WHEN** the native AsyncLoading thread finishes a payload while a frame is running
- **THEN** the result waits in the completion mailbox
- **AND** a later game-thread streaming tick integrates it without a worker callback into the asset

#### Scenario: Cooperative browser completion preserves mailbox semantics

- **WHEN** the browser pump executes an accepted read/decode job
- **THEN** its self-contained result enters the same completion path and is integrated before the next referencing packet without a worker thread

#### Scenario: Completion work cannot stall a frame indefinitely

- **WHEN** more completions arrive than the configured per-frame count or byte limit
- **THEN** the tick processes only its allowance
- **AND** remaining completions stay queued in priority order for subsequent ticks

### Requirement: Texture streaming SHALL change residency at mip-prefix granularity

A streamable texture SHALL be representable by a complete low-resolution base and successively finer resident mip prefixes. Requests and evictions SHALL operate on whole mip levels, preserving all smaller levels needed for correct filtering. The active RHI texture or view SHALL expose exactly the resident range required by the backend, and a replacement SHALL become visible only after its upload is ordered with rendering. Regular image sources SHALL use full-source asynchronous reads and decode, while indexed KTX2 sources SHALL read only the header and required level ranges.

#### Scenario: Camera approach increases texture detail

- **WHEN** a textured surface approaches the camera and its next mip is requested
- **THEN** the AsyncLoading thread reads the required KTX2 level bytes
- **AND** a later frame samples the sharper complete texture without an incomplete or uninitialized mip

#### Scenario: Texture eviction retains filtering fallback

- **WHEN** the texture's finest resident mip is evicted
- **THEN** all coarser levels in the new resident prefix remain valid
- **AND** sampling continues with the coarser texture rather than the missing-texture placeholder

### Requirement: Mesh streaming SHALL change residency at whole-mesh LOD granularity

For a mesh with an LOD chain, the streaming service SHALL load and evict independent LOD payloads without changing the serialized thresholds or material assignments. Single-LOD, skinned, procedural, dynamically edited, billboard-only, and otherwise unsupported meshes SHALL use the non-evictable base path. Cluster-cut or visibility-buffer page streaming is not part of this capability; existing cluster rendering SHALL continue to use its mandatory payload while the whole-mesh fallback follows these residency rules.

#### Scenario: Evicted mesh LOD reloads with the same materials

- **WHEN** a high-detail LOD is evicted and later requested again
- **THEN** its geometry is read and uploaded again without rebuilding the scene
- **AND** its original submesh-to-material mapping is preserved

#### Scenario: Unsupported mesh remains safe

- **WHEN** a procedural or dynamically edited mesh is registered
- **THEN** it uses the synchronous or non-evictable path
- **AND** streaming never discards its only editable copy

### Requirement: Budget pressure SHALL evict detail by priority without invalidating active frames

When a committed request exceeds available capacity, the game thread SHALL select non-base mip levels or LODs using low demand, least-recent use, distance, and dwell time. Shared-pool operation SHALL consider both resource types using the same priority policy; separate-pool operation SHALL evict only within the pressured pool. Eviction SHALL release game-thread ownership logically immediately, while RHI destruction SHALL remain deferred until all frames using the retired generation have completed. A failed allocation or read SHALL retain the previous valid fallback and report the failure without retrying every frame.

#### Scenario: Shared pool evicts the lowest-value detail across types

- **WHEN** a high-priority mesh request needs space and an old distant texture mip is the lowest-value resident detail
- **THEN** the texture mip is evicted before a newer visible mesh LOD

#### Scenario: Retired RHI data remains valid for an in-flight frame

- **WHEN** eviction occurs while the render thread is drawing the previous resource generation
- **THEN** that frame completes with valid resource storage
- **AND** destruction executes only after the frame's retirement barrier

#### Scenario: Persistent load failure backs off

- **WHEN** a payload read or decode fails
- **THEN** the asset keeps its last valid resident generation
- **AND** the failure is recorded with a retry backoff instead of being submitted every frame

### Requirement: Streaming requests SHALL be generation-checked and cancellable by ownership

Each asset or scene registration SHALL carry a monotonically increasing generation owned by the game thread. Requests and completions SHALL carry copies of that generation. Unload, replacement, path relocation, or disabling streaming SHALL invalidate prior generations. A stale worker result SHALL be discarded during the game-thread pump without touching a replacement asset. Cancellation messages SHALL prevent work not yet started when observed before execution, but correctness SHALL NOT depend on the worker observing cancellation immediately.

#### Scenario: Late result from an unloaded scene is harmless

- **WHEN** a scene is unloaded while one of its texture reads is in flight
- **AND** a new scene later reuses the same canonical path
- **THEN** the old completion is discarded by generation
- **AND** it cannot overwrite or evict the new scene's asset

### Requirement: Streaming SHALL provide explicit idle, flush, and shutdown semantics

A game-thread flush operation SHALL stop admitting new demand, drain work accepted before the flush, process completions, and wait for associated render-thread uploads when a synchronous consumer requires fully resident assets. An idle query SHALL report whether requests, completions, uploads, and deferred releases are empty. Native shutdown SHALL reject new requests, drain or discard worker-owned results, join AsyncLoading, and order remaining RHI destruction before device teardown. Browser shutdown SHALL perform the equivalent drain/discard and RHI ordering without a thread join. A wait API SHALL NOT be invoked from AsyncLoading or the render thread; browser flush SHALL NOT wait on work that requires a future browser callback without yielding control through an asynchronous consumer.

#### Scenario: Deterministic test flush

- **WHEN** a test requests full detail and calls the game-thread streaming flush
- **THEN** the call returns after accepted loads and uploads finish
- **AND** the requested resident generations are ready for drawing

#### Scenario: Cooperative browser flush converges

- **WHEN** all accepted browser reads/decode jobs are MEMFS-local and a flush is requested
- **THEN** the inline pump drains them and inline RHI jobs complete before the flush reports idle

#### Scenario: Shutdown with queued work is clean

- **WHEN** the application exits with pending reads and deferred RHI releases
- **THEN** native AsyncLoading is joined or browser cooperative work is drained/discarded and render resources are retired in valid device order
- **AND** ASAN/native tests report no use-after-free or leaked streaming state

### Requirement: Streaming behavior SHALL be observable and controllable for diagnostics

The engine SHALL expose per-pool configured, resident, base, in-flight, and peak bytes; request, completion, upload, eviction, cancellation, failure, and stale-result counts; queue depths; and per-asset desired and resident detail. A debug view SHALL identify fallback use, pending detail, over-budget state, and evictions. Runtime controls SHALL support pausing demand, forcing full detail, forcing a small pool for tests, and flushing. Tracy zones SHALL cover worker reads, game-thread integration, upload jobs, and waits.

#### Scenario: Small-pool test explains residency decisions

- **WHEN** a test forces a pool below full-detail working-set size and approaches an asset
- **THEN** diagnostics show its desired detail, resident detail, pending request, and any eviction reason
- **AND** pool byte counters match the sum of committed per-asset records

### Requirement: A representative streaming scene SHALL exercise real camera-driven demand

The repository SHALL include a streaming test scene built from existing textured models, including meshes with generated or existing LOD chains and enough unique content to exceed a small test pool. A deterministic camera path SHALL move between near and distant views. Automated tests SHALL cover base loading, detail promotion, fallback, shared and separate pools, eviction and reload, cancellation on scene unload, synchronous compatibility, loose and pak inputs, and threaded and single-threaded rendering. Converged streamed output SHALL be compared with non-streamed full-detail output using image metrics rather than byte-identical PNG comparisons.

#### Scenario: Camera tour forces streaming transitions

- **WHEN** the streaming scene runs its deterministic camera tour with a constrained pool
- **THEN** tests observe at least one mip promotion, one mesh LOD promotion, one eviction, and one subsequent reload
- **AND** every rendered frame has valid fallback resources

#### Scenario: Streamed and immediate modes converge

- **WHEN** the camera stops and streaming is flushed to the same detail selected by immediate mode
- **THEN** the streamed and non-streamed images meet the configured visual-difference tolerance
- **AND** asset diagnostics report no pending requests or failed uploads
