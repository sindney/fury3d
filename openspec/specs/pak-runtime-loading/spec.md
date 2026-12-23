# pak-runtime-loading

## Purpose

Runtime loading of deployed scenes from `.pak` archives: the asset backend abstraction that routes every asset byte read through a canonical-path interface (loose filesystem vs mounted pak), booting `fury` directly from a pak, transparent LZ4 decompression with integrity verification, compressed KTX2 texture upload, and the async loading worker thread.

## Requirements

### Requirement: All asset byte access SHALL go through an asset backend interface

The engine SHALL route every asset file read (textures, meshes, audio, scripts, scene files) through an asset backend interface keyed by canonical asset path. Two backends SHALL exist: `FileSystemBackend` (loose files, today's behavior, the default) and `PakBackend` (a mounted pak). Callers (scene loader, texture loader, Lua bindings) SHALL NOT know which backend is serving a request: the same load call works against loose files in the editor and against a pak in a deployed build, with an unmodified scene file.

#### Scenario: Same scene loads from loose files and from pak

- **WHEN** a scene is loaded once from loose files and once from a pak built from those files
- **THEN** both loads succeed and produce equivalent scenes (same nodes, same materials, same texture contents)
- **AND** the scene file used for the pak load is byte-identical to the loose one

#### Scenario: Filesystem backend is the default

- **WHEN** the engine starts with no pak mounted
- **THEN** all asset reads resolve against the working directory exactly as before this change

### Requirement: `fury` SHALL boot directly from a `.pak` file

When `fury` is invoked with a `.pak` path as its scene argument, it SHALL mount the pak, read the boot entry from the index, and load that scene through the asset backend. `fury scene.pak` SHALL be sufficient to play a deployed scene. When invoked with a loose scene file that has a sibling `<scene>.pak`, the engine SHALL mount that pak automatically so a deployed folder of `scene.bin` + `scene.pak` also plays without extra arguments.

#### Scenario: Pak boot

- **WHEN** a user runs `./fury game.pak`
- **THEN** the pak is mounted, its boot scene loads, and gameplay starts with no loose asset files present

#### Scenario: Sibling pak auto-mount

- **WHEN** a user runs `./fury scene.bin` and `scene.pak` sits next to it
- **THEN** the pak is mounted and asset requests resolve from it

#### Scenario: Loose files win when no pak exists

- **WHEN** a user runs `./fury scene.bin` with no sibling pak
- **THEN** assets load from the working directory as today

### Requirement: PakBackend SHALL serve entry bytes with transparent decompression

PakBackend SHALL look up canonical paths in the pak index, read the entry's data region, and decompress LZ4 entries to their recorded uncompressed size before returning bytes to the caller. A read for a path absent from the index SHALL fail the same way a missing loose file fails (same error surface to callers). Entry integrity SHALL be verified against the recorded content hash on read, with a clear error on mismatch.

#### Scenario: LZ4 entry returns original bytes

- **WHEN** a caller requests an entry stored LZ4-compressed
- **THEN** the returned bytes equal the original uncompressed content and length

#### Scenario: Missing path mirrors missing-file behavior

- **WHEN** a caller requests `textures/nope.png` that is not in the pak index
- **THEN** the load fails with the same error shape as a missing loose file (no crash, no null-texture silence beyond existing behavior)

#### Scenario: Corrupt entry is detected

- **WHEN** an entry's bytes are corrupted on disk
- **THEN** the read fails with an integrity error naming the entry path

### Requirement: Cooked textures SHALL upload as compressed GL textures

When a texture's bytes are a cooked `.ktx2` with a block-compressed payload, the texture loader SHALL parse the KTX2 header, DFD and level index and upload every mip level via `glCompressedTexImage2D` with the GL internal format matching the vkFormat (BC1/BC3/BC5 on legacy target, BC7/BC6H on modern), accounting for KTX2's smallest-first level order. Files with a supercompression scheme other than none SHALL be rejected with a clear error (runtime transcoding is a future upgrade). Regular image files SHALL keep the existing upload path. If the runtime GL context lacks support for the texture's compressed format, the loader SHALL log a clear per-texture error and substitute the engine's missing-texture placeholder rather than crash.

#### Scenario: BC7 texture uploads all mips

- **WHEN** a cooked BC7 `.ktx2` with 11 mip levels loads on a GL 4.2+ context
- **THEN** each mip level is uploaded with `glCompressedTexImage2D` in largest-first order and the texture is complete

#### Scenario: Supercompressed input is rejected clearly

- **WHEN** a `.ktx2` with a non-none supercompression scheme reaches the loader
- **THEN** it fails with an error naming the file and the unsupported scheme (no crash, no garbage upload)

#### Scenario: Modern pak on legacy-only context degrades cleanly

- **WHEN** a pak cooked with `--texture-target modern` loads on a context without BPTC support
- **THEN** each BC7/BC6H texture logs an unsupported-format error and renders as the placeholder, and the scene otherwise loads

### Requirement: AssetBackend SHALL support verified ranged byte reads

`AssetBackend` SHALL provide a ranged read operation keyed by canonical path, uncompressed byte offset, and byte count, in addition to the existing whole-entry read. `FileSystemBackend` SHALL seek and read only the requested range. `PakBackend` SHALL read stored ranges directly or decompress only the compression blocks intersecting the request. Every intersecting compressed block SHALL be verified against its recorded block hash before bytes are returned. Whole-entry reads SHALL continue to verify the full content hash. Invalid ranges SHALL fail clearly without reading beyond the entry or returning partial success as a complete result.

#### Scenario: Loose KTX2 mip range read

- **WHEN** a caller requests the byte range for one KTX2 mip level from a loose file
- **THEN** the filesystem backend returns exactly that level's bytes
- **AND** it does not read the entire texture payload

#### Scenario: Compressed pak range touches two blocks

- **WHEN** a requested uncompressed range crosses a 64 KiB pak block boundary
- **THEN** only the two intersecting compressed blocks are read, verified, and decompressed
- **AND** the returned bytes equal the same range from a whole-entry read

#### Scenario: Corrupt block fails a ranged read

- **WHEN** compressed bytes in an intersecting pak block no longer match the block hash
- **THEN** the ranged read fails with an integrity error naming the entry and block
- **AND** unrelated blocks are not read

#### Scenario: Range is outside the asset

- **WHEN** offset plus count exceeds the entry's uncompressed size
- **THEN** the backend returns a range error and no partial payload is accepted as complete

### Requirement: Asset reads SHALL be servable from an async loading thread

Native engine builds SHALL provide one dedicated AsyncLoading thread separate from the game and render threads. Callers SHALL submit immutable asset read requests containing a canonical path, optional byte range, priority, and caller generation. The worker SHALL perform filesystem/pak reads, decompression, and CPU-only conversion into self-contained byte or plain-data payloads through a worker-owned backend session. Completion results SHALL be transferred by value through a bounded mailbox and integrated on the game thread's per-frame streaming pump. The worker SHALL NOT invoke callbacks into scene objects, access `EntityManager`, or touch any graphics API. RHI upload SHALL remain on the render thread, ordered by game-thread jobs. A synchronous read through the same backend SHALL remain available for callers that need immediate bytes. The async path SHALL be exercised by scene texture preloading, texture mip streaming, and mesh LOD streaming.

The native worker-owned backend session SHALL have its own file handles or cursors and immutable mount metadata. Mutable backend cursors, request buffers, and partially decoded payloads SHALL NOT be shared with the game thread. Queue synchronization SHALL be confined to the mailbox implementation; asset and residency state SHALL remain game-thread-owned.

Browser builds SHALL use an explicit inline/cooperative mode of the same loader rather than constructing `std::thread`. The mode SHALL factor one immutable request's read/decode work into a callable job, execute bounded jobs from the game-thread pump, and place results in the same completion mailbox. Its MEMFS backend session SHALL preserve independent cursor/range semantics and all integrity checks. Inline mode SHALL be represented by explicit loader state, not inferred from `std::thread::joinable()`.

#### Scenario: Async request completes on the main thread

- **WHEN** a native texture read is requested asynchronously during scene load
- **THEN** the AsyncLoading thread performs the disk read and decompression
- **AND** the completion result is integrated during the game-thread pump in a later frame

#### Scenario: Browser request completes cooperatively

- **WHEN** a browser texture read is requested during scene load
- **THEN** a bounded game-thread pump performs the MEMFS read/decode and integrates the result through the same mailbox without creating a thread

#### Scenario: Sync and async paths return identical bytes

- **WHEN** the same pak entry or entry range is read synchronously, through the native worker, and through browser inline mode
- **THEN** all paths return byte-identical content

#### Scenario: Worker never touches graphics or scene state

- **WHEN** assets load through the native async path
- **THEN** no RHI call, `EntityManager` access, material access, or render-object access is made from the worker
- **AND** thread checks and Tracy zones attribute reads and decompression to AsyncLoading

#### Scenario: Pak mounts do not share a file cursor

- **WHEN** the game thread performs a synchronous read while native AsyncLoading reads another range from the same pak
- **THEN** each operation uses an independent cursor
- **AND** both results match the corresponding whole-entry bytes without a data race

#### Scenario: Obsolete result is handed off without asset access

- **WHEN** a generation is invalidated before the worker or inline job finishes
- **THEN** the job still returns only its self-contained result
- **AND** the game-thread pump discards it without dereferencing a stale asset pointer
