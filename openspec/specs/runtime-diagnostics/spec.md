# runtime-diagnostics Specification

## Purpose

Registry-backed `stat <group>` overlay panels and `dump <group>` log snapshots: translucent fixed-size stacked stat panels for streaming, rendering, pak, engine, and memory metrics; shared binary-size/time formatting; deterministic asset, streaming residency, and pak mount dumps emitted through ordinary engine logging.

## Requirements

### Requirement: Stat commands SHALL share a registry-backed toggle and panel framework

The engine SHALL register `stat streaming`, `stat rendering`, `stat pak`, `stat engine`, and `stat memory` as individual commands in the `stat` group. Each command SHALL toggle its panel for the current process, log a short opened/closed message, and reuse the same panel renderer and typed metric-row API. Stat open state SHALL NOT be persisted as a CVar setting.

A stat invocation without GUI support SHALL return a clear unavailable result without crashing or changing panel state. Commands SHALL remain discoverable through help, listing, fuzzy completion, Lua dispatch, and generated console documentation.

#### Scenario: Repeated command toggles one panel

- **WHEN** the user executes `stat streaming` twice
- **THEN** the first invocation opens only the streaming panel
- **AND** the second invocation closes it
- **AND** both invocations log a brief state change

#### Scenario: Stat commands are discoverable

- **WHEN** the user lists or completes entries matching `stat`
- **THEN** every registered stat command appears with its own compact help
- **AND** generated `docs/CONSOLE_API.md` contains the same command descriptors

#### Scenario: Headless stat reports unavailable

- **WHEN** a no-GUI run executes `stat engine`
- **THEN** the result states that stat panels require GUI support
- **AND** no ImGui context is created

### Requirement: Stat panels SHALL have fixed translucent stacked layouts

Every stat panel SHALL have a fixed logical width and a fixed descriptor-defined height, scaled consistently with the UI. Panels SHALL use a translucent background and aligned Metric/Value tables. They SHALL NOT be movable, resizable, dockable, editable, or persisted in ImGui window settings, and SHALL NOT capture gameplay input.

The first panel SHALL anchor to the top-left of the game screen with fixed padding. In the editor, the anchor SHALL be the Viewport content region's top-left. Multiple panels SHALL stack vertically in activation order with a fixed gap; closing a panel SHALL move later panels upward to fill the gap. A hidden editor Viewport SHALL suppress drawing without clearing panel toggle state.

#### Scenario: Three panels stack in activation order

- **WHEN** the user opens rendering, then streaming, then engine stats
- **THEN** their fixed-size panels appear vertically in that order from the viewport's top-left
- **AND** no panel can be dragged or resized

#### Scenario: Closing the middle panel repacks the stack

- **GIVEN** rendering, streaming, and engine panels are open in that order
- **WHEN** the user toggles streaming off
- **THEN** the engine panel moves into the position previously occupied by streaming
- **AND** rendering remains at the first position

#### Scenario: Editor stats stay inside the viewport workflow

- **WHEN** stats are enabled in `furye`
- **THEN** they originate at the Viewport content top-left rather than the editor window's global top-left
- **AND** they do not create a second developer console overlay

### Requirement: Metric formatting SHALL use consistent binary sizes and time units

Shared stat and dump formatters SHALL display byte quantities in KiB below 1 MiB and MiB at or above 1 MiB using 1024-based units. Durations SHALL display in ms below one second and in seconds at or above one second. Formatting SHALL use fixed documented precision, locale-independent decimal points, and `N/A` for unavailable values rather than zero.

#### Scenario: Small and large byte values use appropriate units

- **WHEN** a row contains 1536 bytes and another contains 3145728 bytes
- **THEN** they display as `1.50 KiB` and `3.00 MiB`

#### Scenario: Durations cross the one-second boundary

- **WHEN** a duration is 0.016 seconds and another is 1.25 seconds
- **THEN** they display as `16.00 ms` and `1.25 s`

#### Scenario: Missing GPU time is explicit

- **WHEN** a backend has no numeric GPU frame-time provider
- **THEN** the GPU timing row displays `N/A`
- **AND** no timing value is inferred from Tracy or presented as zero

### Requirement: Stat streaming SHALL show live pool and work metrics without asset listings

`stat streaming` SHALL show enable/pause/force-full-detail state, shared/separate pool mode, configured/resident/base/in-flight/peak bytes, over-budget state, read/upload queue counts and bytes, deferred releases, and request/completion/promotion/eviction/cancellation/failure/stale-result counters. A shared pool SHALL be displayed once rather than duplicating and summing identical texture and mesh aggregate stats.

All manager/residency reads SHALL occur on the game thread. The panel SHALL NOT display individual asset names, paths, or residency rows.

#### Scenario: Shared pool is not double counted

- **WHEN** streaming uses one shared 512 MiB pool with 128 MiB resident
- **THEN** the panel shows one shared 512 MiB budget and 128 MiB resident
- **AND** it does not show a 1024 MiB total or 256 MiB combined usage

#### Scenario: Streaming counters update live

- **GIVEN** the streaming panel is open while promotions and evictions occur
- **WHEN** subsequent frames are displayed
- **THEN** pool usage, queue depths, and transition counters reflect recent game-thread snapshots
- **AND** no per-asset table is created

### Requirement: Stat rendering SHALL show frame, draw, primitive, pass, and thread metrics

`stat rendering` SHALL show FPS, game-frame duration, last completed render-thread CPU duration, draw calls, primitives/triangles, actually executed pass count, mesh/skinned-mesh/light counts, and render-thread enabled state. Render-side values SHALL arrive through atomics or the existing frame-result mailbox; the panel SHALL NOT invoke RHI functions or wait for the render thread.

Draw and primitive accounting SHALL use consistent units across indexed, instanced, and indirect RHI submission paths. Indirect primitive totals SHALL derive from available command metadata or be labelled partial/unavailable. GPU frame time SHALL be optional and display `N/A` where no backend-neutral numeric result exists.

#### Scenario: Render-threaded frame publishes metrics

- **WHEN** a render-threaded frame completes with recorded draw, primitive, pass, and CPU timing data
- **THEN** the next panel snapshot shows those completed-frame values
- **AND** collection introduces no game/render-thread data race or blocking GPU query

#### Scenario: Indirect draws use consistent accounting

- **WHEN** a frame includes indirect cluster draws with known batch metadata
- **THEN** draw-call and primitive rows include their contribution
- **AND** any primitive total that cannot be determined is marked partial/unavailable

### Requirement: Stat pak SHALL summarize mounted packages without listing their contents

`stat pak` SHALL show mounted pak count, total entry count, total uncompressed entry bytes, and boot-entry count. Mount snapshots SHALL copy shared pak references under the mount lock and inspect immutable pak metadata after releasing it. Paths and individual entry names SHALL belong to `dump pak`, not the live stat panel.

#### Scenario: Mounted paks produce aggregate metrics

- **GIVEN** two paks are mounted with 100 and 50 entries
- **WHEN** `stat pak` is visible
- **THEN** it reports two mounted paks and 150 total entries
- **AND** no mount-path or packaged-file list is shown

### Requirement: Stat engine SHALL count scene objects and supported component types

`stat engine` SHALL use game-thread scene traversal to show active-scene node and component totals and fixed metric rows for supported categories including static/skinned/instanced meshes, lights, cameras, particle systems, and terrain. Scene access SHALL NOT introduce locks or render-thread dereferences. Object names and hierarchy rows SHALL NOT appear in the stat panel.

#### Scenario: Scene changes update object counts

- **GIVEN** the engine panel is open
- **WHEN** a node with a static mesh component is added and a later snapshot is taken
- **THEN** node, component, and static-mesh counts increase consistently
- **AND** no object-name listing is emitted

### Requirement: Stat memory SHALL label the scope of every total

`stat memory` SHALL show tracked texture CPU/RHI bytes, streaming resident/base/in-flight bytes, loader pending/cache bytes, and active-scene resource counts. Texture accounting SHALL use byte-precision 64-bit publication-safe counters. Rows SHALL identify their scope and SHALL NOT claim to represent process RSS, all CPU allocations, or complete backend allocator usage.

#### Scenario: Memory rows distinguish tracked categories

- **GIVEN** tracked texture memory and streaming pool memory differ
- **WHEN** the memory panel is visible
- **THEN** each value appears under its own explicitly scoped row
- **AND** the panel does not add them into a claimed total process-memory value

### Requirement: Dump memory SHALL log a deterministic asset snapshot

`dump memory` SHALL collect and deduplicate loaded/active assets, then log them in a fixed type order covering textures, static meshes, skeletal meshes, materials, animation clips, particle assets, heightmaps/terrain, ocean assets, and probe-volume assets. Each row SHALL include a stable name/path or id and available CPU/RHI byte counts; unknown sizes SHALL be explicit. Empty groups SHALL print `(none)`.

Providers SHALL release asset/registry locks before sorting and logging. Repeating a dump over unchanged state SHALL produce byte-identical output independent of hash-map iteration order.

#### Scenario: Dump covers asset types in sequence

- **GIVEN** loaded textures, static meshes, skeletal meshes, and particle assets exist
- **WHEN** the user executes `dump memory`
- **THEN** the log contains their grouped rows in the documented type order
- **AND** each known size uses the shared KiB/MiB formatter

#### Scenario: Dump is deterministic and deduplicated

- **GIVEN** two scene nodes reference the same texture
- **WHEN** `dump memory` runs twice without asset changes
- **THEN** the texture appears once per dump
- **AND** both dump outputs are byte-identical

### Requirement: Dump streaming SHALL log detailed residency snapshots

`dump streaming` SHALL log the pool/configuration/counter summary followed by every active-scene streamed texture and mesh. Rows SHALL sort by asset type then canonical key and include desired/finest/resident detail, base/pending/failure state, committed CPU/RHI bytes, and available error text. The collector SHALL be shared with or replace the former editor Streaming-tab collector rather than maintaining divergent diagnostics.

#### Scenario: Streaming dump explains fallback residency

- **GIVEN** a texture has desired mip 0, resident mip 3, a pending request, and known resident bytes
- **WHEN** `dump streaming` executes
- **THEN** its log row identifies the texture and reports those desired/resident/pending/byte fields
- **AND** the live stat streaming panel contains no corresponding asset row

### Requirement: Dump pak SHALL log mounted-package briefs

`dump pak` SHALL log one deterministic row per mounted pak containing path, boot entry, entry count, and total uncompressed bytes. It SHALL NOT dump every packaged file unless a separate explicit entry-listing operation is introduced.

#### Scenario: Pak dump lists mounts not entries

- **GIVEN** two mounted paks contain many files
- **WHEN** `dump pak` executes
- **THEN** exactly one brief row per mounted pak is logged in stable path order
- **AND** individual packaged filenames are not emitted

### Requirement: Dumps SHALL use ordinary logging and work without ImGui

Dump implementations SHALL emit snapshots through the existing `FURYI`/`FURYE` logging path and return a short completion summary. They SHALL NOT call a console-specific output API. Full output SHALL reach every configured log destination, while bounded UI buffers MAY retain only the tail and SHALL indicate dropped output.

#### Scenario: Headless dump reaches normal logs

- **WHEN** a no-GUI test executes `dump memory` or `dump streaming`
- **THEN** the snapshot appears in the configured core log output
- **AND** no GUI context is required

#### Scenario: Large dump respects bounded console history

- **WHEN** a dump emits more lines than the console ring can retain
- **THEN** complete output remains in the normal log destinations
- **AND** the game/editor console retains the most recent bounded output and reports dropped lines
