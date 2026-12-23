# pak-runtime-loading delta

## MODIFIED Requirements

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
