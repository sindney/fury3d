# render-thread

## ADDED Requirements

### Requirement: Streamed RHI uploads SHALL use ordered jobs with game-thread acknowledgments

The game thread SHALL submit immutable streamed texture and mesh payloads to the GL/RHI-owning thread through the existing render-job path. A job SHALL own or move its payload and all creation parameters, execute before the next frame that references its resource generation, and post a compact success/failure acknowledgment to the game-thread streaming mailbox. The game thread SHALL NOT mutate a payload after submission. Single-threaded mode SHALL execute the same job synchronously. AsyncLoading SHALL never submit or execute graphics work directly.

#### Scenario: Upload is ordered before use

- **WHEN** the game thread integrates a completed mip or LOD and references its new generation in the next frame
- **THEN** the upload job executes before that frame's draws
- **AND** the previous valid generation is used if the upload acknowledgment reports failure

#### Scenario: Single-threaded and threaded modes share the job contract

- **WHEN** the same streaming request runs with render threading on and off
- **THEN** both modes commit equivalent resident payloads
- **AND** only the execution timing of the upload job differs

### Requirement: Render frames SHALL retain streamed resource generations until retirement

Each render snapshot or draw resource record SHALL retain the exact immutable RHI resource generation it references. Replacement or eviction on the game thread SHALL enqueue retirement rather than directly destroying storage. The render thread SHALL release the retired generation only after every submitted frame and draw command referencing it has completed. Raw GPU handles SHALL NOT be cached independently of this generation lifetime. Explicit scene teardown SHALL be permitted to use a render flush, but ordinary mip or LOD replacement SHALL NOT require a full render-thread flush.

#### Scenario: Old mesh generation survives an in-flight draw

- **WHEN** a mesh LOD is replaced after a frame containing its old vertex/index buffers has been submitted
- **THEN** the old buffers remain valid until that frame finishes
- **AND** the next frame references only the new generation

#### Scenario: Repeated camera motion does not grow deferred releases

- **WHEN** streamed resources are replaced over thousands of frames
- **THEN** completed frame generations are reclaimed
- **AND** deferred-release queue depth returns to its bounded steady state

### Requirement: Streamed texture replacement SHALL preserve a complete sampling fallback on every RHI backend

Streamed texture creation, mip views or mip-range selection, and replacement SHALL use the common RHI resource interface so OpenGL, Vulkan, and Metal obey the same residency contract. At every draw, the bound texture generation SHALL have a complete resident mip range and valid sampler configuration. Backend resource deletion SHALL follow the backend's GPU-lifetime rules in addition to frame retirement. No backend-specific streaming state SHALL live in AsyncLoading or scene objects.

#### Scenario: Texture promotion is valid on each backend

- **WHEN** a streamed texture gains a finer mip prefix on OpenGL, Vulkan, or Metal
- **THEN** draws after the ordered upload sample a complete texture or view
- **AND** sampler mip limits match the resident range

#### Scenario: Metal GPU lifetime outlives frame submission

- **WHEN** Metal retires a replaced texture or buffer after its final referencing frame
- **THEN** storage remains valid until the corresponding GPU completion fence
- **AND** no in-use resource is returned to a pool or destroyed at command-buffer submission time

## MODIFIED Requirements

### Requirement: GL resource uploads and destruction SHALL be marshaled to the GL-owning thread

Texture, mesh, and shader GL uploads SHALL execute immediately when requested on the GL-owning thread and SHALL be enqueued as render-thread jobs otherwise. GL handle destruction SHALL be enqueued when initiated from any non-GL thread. Non-streamed scene/pipeline loads triggered from the game thread (editor open/import, Lua scene load) SHALL end with a render-thread flush so post-load behavior matches single-threaded mode. A demand-streamed scene load SHALL order base-resource jobs before the next referencing frame but SHALL NOT flush or wait for all high-detail requests; its immediate-load and streaming-flush APIs retain the synchronous guarantee. Draws referencing a not-yet-uploaded resource SHALL bind the engine dummy resources, a valid lower-detail streamed generation, or skip a mesh whose base is not ready instead of crashing.

#### Scenario: Editor opens a scene while rendering

- **WHEN** furye loads a scene file mid-session with threading enabled and streaming disabled or an immediate-load flush requested
- **THEN** all texture/shader/FBO GL work happens on the render thread
- **AND** the first rendered frame after load is complete and correct

#### Scenario: Editor opens a demand-streamed scene

- **WHEN** furye loads a streamable scene without requesting immediate full residency
- **THEN** base-resource jobs execute before the next referencing frame
- **AND** high-detail loads continue without a scene-load render flush
- **AND** pending draws use valid fallback generations

#### Scenario: Lua mesh edit while threaded

- **WHEN** a Lua script rewrites mesh vertex channels via `Mesh.SetPositions` during threaded rendering
- **THEN** the upload executes on the render thread and the new data appears without data races
