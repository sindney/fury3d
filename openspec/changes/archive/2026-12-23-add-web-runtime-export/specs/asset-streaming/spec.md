# asset-streaming delta

## MODIFIED Requirements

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
