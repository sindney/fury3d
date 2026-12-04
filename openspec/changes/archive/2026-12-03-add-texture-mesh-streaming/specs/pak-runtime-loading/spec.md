# pak-runtime-loading

## ADDED Requirements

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

## MODIFIED Requirements

### Requirement: Asset reads SHALL be servable from an async loading thread

The engine SHALL provide one dedicated AsyncLoading thread separate from the game and render threads. Callers SHALL submit immutable asset read requests containing a canonical path, optional byte range, priority, and caller generation. The worker SHALL perform filesystem/pak reads, decompression, and CPU-only conversion into self-contained byte or plain-data payloads through a worker-owned backend session. Completion results SHALL be transferred by value through a bounded mailbox and integrated on the game thread's per-frame streaming pump. The worker SHALL NOT invoke callbacks into scene objects, access `EntityManager`, or touch any graphics API. RHI upload SHALL remain on the render thread, ordered by game-thread jobs. A synchronous read through the same backend SHALL remain available for callers that need immediate bytes. The async path SHALL be exercised by scene texture preloading, texture mip streaming, and mesh LOD streaming.

The worker-owned backend session SHALL have its own file handles or cursors and immutable mount metadata. Mutable backend cursors, request buffers, and partially decoded payloads SHALL NOT be shared with the game thread. Queue synchronization SHALL be confined to the mailbox implementation; asset and residency state SHALL remain game-thread-owned.

#### Scenario: Async request completes on the main thread

- **WHEN** a texture read is requested asynchronously during scene load
- **THEN** the AsyncLoading thread performs the disk read and decompression
- **AND** the completion result is integrated during the game-thread pump in a later frame

#### Scenario: Sync and async paths return identical bytes

- **WHEN** the same pak entry or entry range is read synchronously and asynchronously
- **THEN** both paths return byte-identical content

#### Scenario: Worker never touches graphics or scene state

- **WHEN** assets load through the async path
- **THEN** no RHI call, `EntityManager` access, material access, or render-object access is made from the worker
- **AND** thread checks and Tracy zones attribute reads and decompression to AsyncLoading

#### Scenario: Pak mounts do not share a file cursor

- **WHEN** the game thread performs a synchronous read while AsyncLoading reads another range from the same pak
- **THEN** each operation uses an independent cursor
- **AND** both results match the corresponding whole-entry bytes without a data race

#### Scenario: Obsolete result is handed off without asset access

- **WHEN** a generation is invalidated before the worker finishes
- **THEN** the worker still returns only its self-contained result
- **AND** the game-thread pump discards it without dereferencing a stale asset pointer
