# Asset streaming

Texture and whole-mesh LOD streaming keeps a small usable base resident while higher detail loads on the `AsyncLoading` worker. It is enabled by default for eligible content. Streaming is optional per launch, and existing synchronous/immediate consumers remain supported.

## Configuration

Pass options as `--<name>=<value>`, set the same name in the environment, or set the name in the `Engine.run` options table. CLI values override Lua values; environment values apply where no CLI override exists.

| Option | Default | Meaning |
| --- | ---: | --- |
| `streaming` | `1` | Enable demand streaming. `0` selects synchronous full-detail loads. |
| `streaming_pool_mib` | `512` | Shared texture/mesh pool in MiB. |
| `streaming_separate_pools` | `0` | Use independent texture and mesh pools. |
| `streaming_texture_pool_mib` | `256` | Texture pool in separate mode. |
| `streaming_mesh_pool_mib` | `256` | Mesh pool in separate mode. |
| `streaming_base_texture_size` | `64` | Largest dimension of the non-evictable coarse texture tail. |
| `streaming_queue_requests` | `64` | Maximum queued/active read requests. |
| `streaming_queue_mib` | `256` | Read staging/cache allowance in MiB. |
| `streaming_completion_requests` | `8` | Maximum worker completions integrated per pump. |
| `streaming_completion_mib` | `64` | Completion bytes integrated per pump. |
| `streaming_upload_requests` | `4` | Maximum uploads submitted per pump. |
| `streaming_upload_mib` | `64` | Upload staging allowance in MiB. |
| `streaming_promote_threshold` | `0.65` | Minimum normalized visible demand for promotion. |
| `streaming_evict_threshold` | `0.2` | Visible-demand eviction threshold. |
| `streaming_dwell_seconds` | `2` | Minimum residency before ordinary eviction. |
| `streaming_hidden_grace_seconds` | `10` | Grace period before hidden assets lose residency preference. |

Pool sizes are validated before the worker starts. Runtime `ResizePools` is a test/debug operation and uses the same MiB units.

## Residency and logical accounting

A pool is a logical byte budget, not a shared GPU allocation arena. `resident_bytes = retained_cpu_bytes + rhi_bytes`; read staging and upload overlap are bounded separately. Driver padding, non-streamable assets, and process RSS are not a hard memory cap.

Texture KTX2 residency is a complete mip prefix ending at 1x1. The coarse base tail is read as one contiguous range and retained. Promotion creates a complete replacement texture with matching sampler mip limits; eviction removes the finest levels first. No draw is intended to see an incomplete mip chain. Ordinary PNG/JPEG/BMP/TGA sources use full-source asynchronous decode and generated full mip chains, so they do not support partial-file reads or high-detail eviction.

Mesh residency is whole-LOD geometry. LOD0 is finest and the coarsest LOD is the mandatory base. The desired tier is selected from screen coverage; drawing uses that tier when resident, otherwise the nearest coarser resident tier, then the finest valid base-capable tier. A mesh with no ready base is skipped. Instanced demand requests the finest tier needed by any visible instance, while each instance draws a valid resident fallback from its frame packet.

Base CPU/RHI bytes count against the pool but are not ordinary eviction candidates. If mandatory bases exceed the pool, they remain usable, `over_budget` is reported, and further detail is deferred. Explicit pool shrinking may produce this state temporarily.

## MSTR and pak versions

`MSTR_` schema 1 stores independently readable, aligned LOD chunks with integrity and compression metadata, vertex layout, bounds, submesh ranges, thresholds, and byte costs. Tangent streams use the engine's vec3 layout. Chunks are read, verified, and decoded only on `AsyncLoading`; `Mesh::Serialize` never runs on that worker. Descriptors are content-keyed by full geometry/layout/schema inputs and cached in the DDC with `.mstr` extension.

Eligible multi-LOD meshes generate these artifacts during import/native save. Single-LOD, legacy-inline, skinned, procedural, dynamically edited, billboard-only, and unsupported meshes remain pinned. Cluster-cut payloads remain mandatory and fully resident; streaming applies only to their whole-mesh fallback.

Cook records validated sidecars in `stream_meshes`. Package includes them by content key, so packaged scenes can boot without source models or a DDC. A descriptor whose payload is missing or invalid is an error, not a valid streaming artifact. Legacy inline meshes need no sidecar.

Pak format 2 stores per-uncompressed-block SHA-1 hashes for verified ranged reads. Pak format 1 remains supported for whole-entry reads only; ranged requests against it require repackaging. Whole-entry reads retain their existing integrity checks. Repackaging produces stream-capable paks without changing the source scene.

## Immediate loads, tools, and editor edits

`fury exec` and other consumers without the runtime streaming service decode `MSTR_` sidecars synchronously into complete pinned meshes. Cook revalidates the content key against that geometry before packaging it. Legacy inline and streaming-disabled scenes use the existing render-flush guarantee. Demand-streamed scene loads register metadata and schedule bases without a full-detail scene-load flush.

Mesh serialization, simplification, LOD replacement/clearing, and Lua geometry reads or writes materialize the full chain before use. Dynamic edits clear the streaming key and pin the result. Synchronous compatibility loads preserve it only while the geometry still hashes to the same key, allowing cook to include the original sidecar.

Texture reload through `CreateFromImage` detaches the old streaming registration and performs a synchronous full-source load. Pipeline loads and non-streamed scene loads retain their render-thread flush behavior.

## Diagnostics and controls

`stat streaming` shows live shared/separate pool configuration, resident/base/in-flight/peak bytes, queued work, over-budget state, promotions, evictions, failures, and stale results in the shared stat overlay. It contains metrics, not per-asset rows. `dump streaming` logs a deterministic pool summary followed by every active-scene streamed texture/mesh with desired/resident detail, pending/failure state, committed bytes, and errors. Pause, force-full-detail, and flush controls remain available through `r.streaming.pause`, `r.streaming.forceFullDetail`, and `r.streaming.flush`. Tracy zones cover worker reads, integration, uploads, and flush waits; plots cover pool bytes, queues, transitions, fallbacks, failures, and stale results.

Lua exposes:

- `Streaming.GetConfig()`, `GetPoolStats("texture"|"mesh")`, and `GetCounters()`.
- `Streaming.GetTextureResidency(texture)`, `GetMeshResidency(mesh)`, and `GetResidency(canonical_key)`.
- `Streaming.Pause()`, `Resume()`, `ForceFullDetail(bool)`, and `ResizePools(separate, shared_mib, texture_mib, mesh_mib)`.
- `Streaming.Pump()`, `Flush(optional_full_detail)`, and `IsIdle()`.

Texture residency reports logical levels plus source/RHI dimensions, RHI mip count, and sampler base/max mip. Mesh residency reports desired and resident tiers, pending state, generation, committed bytes, failures, and the last error.

`AssetBackend.MountPak(path)` mounts a pak and drains/restarts the loader as needed. `AssetBackend.MountedBootEntry()` returns its boot scene key.

## Generation lifetime contract

Canonical asset identity is the resolved path or mesh content key plus a monotonically increasing registration generation. Unload, replacement, and path reuse invalidate older work. Worker results contain no scene, material, entity, texture, mesh, or RHI pointers; stale completions are discarded at the game-thread pump.

Successful RHI uploads publish immutable resource generations. Readiness follows the upload acknowledgment, not just worker completion. Frame packets retain shared ownership of every referenced generation. Replacement/eviction unlinks future frames first, then retires old storage through frame-result barriers and backend GPU-lifetime rules. Metal attaches retained resources to a later uncommitted command buffer's completion handler, never an already-committed buffer.

Current and future renderers, including `feature/visibility-buffer`, must use these retained generations or equivalent per-frame residency tokens. Do not cache an unowned raw texture/buffer handle across replacement, eviction, or scene teardown. Draw-command caches must invalidate on generation changes.

## Verification and limitations

Build the streaming gallery fixture from `examples/` with fixture-local sidecar roots (required on every run):

```sh
FIXTURE=../tests/lua/_fixtures/streaming_gallery
FURY_DDC="$PWD/$FIXTURE/ddc" FURY_CLOD_ROOT="$PWD/$FIXTURE/clod" \
    ./fury exec "$FIXTURE/streaming_gallery.bin" "$FIXTURE/setup_streaming_gallery.lua"
```

The fixture is purpose-built from checked-in source assets (`tank.fbx` and three city kit GLBs) into a fresh scene: four unique static streamed meshes (tank, industrial hall, commercial block, skyscraper), each with 3 whole-LOD tiers, arranged as a near depot group around `(0, 0, 0)` and a far city group around `(4000, 0, 0)`. Four textures (`body.jpg`, `wheels.jpg`, `industrial_colormap.png`, `commercial_colormap.png`) are copied beside the scene, and its `.mstr` and `.clod` sidecars live in the fixture's `ddc/` and `clod/` directories. `streaming_disabled` reads those fixture directories directly; loose and pak runs copy them to artifact-local roots so shader and cook caches never touch the checked-in fixture. `streaming_disabled` asserts 4 streamed meshes plus one shared ground mesh / 12 full LODs / 4 valid immediate-mode textures. The deterministic near/far tour is `tests/lua/scenes/streaming_gallery.lua` (it evicts all non-base LODs with a zero pool budget, reloads visible near-group LOD0 under demand, and converges all four meshes back to LOD0 with zero failures). `streaming_gallery_pak` packages into its artifact directory and boots with an empty DDC and CLOD root so all four MSTR payloads and cluster payloads come from the pak. Other focused texture, mesh, instanced, island, and immediate lanes are registered in `tests/manifest.json`.

Native unit coverage runs under `ctest` like the other native suites:

```sh
ctest --test-dir build --output-on-failure -R "asset_loader|asset_backend|asset_streaming|streamed_rhi|texture_payload|mesh_stream"
```

Current limits: one asset worker, whole-mip and whole-LOD granularity, no sparse virtual texturing, no cluster-cut/page streaming, no runtime KTX2 transcoding, and no whole-file-supercompressed KTX2 level streaming. Visual popping is mitigated by fallback residency, priorities, hysteresis, and dwell rather than eliminated. Windows OpenGL 4.6 and Vulkan loose/pak gallery validation passed on 2026-12-03; `feature/visibility-buffer` Windows validation remains separate.
