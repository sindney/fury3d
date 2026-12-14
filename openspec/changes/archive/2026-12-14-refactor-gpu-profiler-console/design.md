## Context

Fury has two independent profiling paths: Tracy CPU/pass timing and a `--gpu-dump` producer with an editor GPU Capture Profiler viewer. The viewer is not a capture or replay tool. gfxrecon-gui v0.1.3 now supplies the missing replay workflow through prebuilt tools and a desktop session CLI.

The v0.1.3 macOS arm64 bundle was verified against Fury's OpenGL renderer: two three-frame captures completed in one process, stopping the controller left Fury running, frame and selected-draw replay succeeded, and `gfxrecon-gui --open <capture.trace>` opened and replayed the trace. The release reports Vulkan desktop capture as Windows-only. Its OpenGL controller retains up to 4 GiB of history, so capture instrumentation must remain opt-in. A user-level gfxrecon settings file can redirect a packaged CLI to older tools; Fury's launcher must isolate or explicitly configure tool paths.

The editor Profiler currently combines Perf and streaming diagnostics and gives shadows their own tab. There is no engine-wide CVar registry; the existing editor Console evaluates Lua through a callback.

## Goals / Non-Goals

**Goals:**

- Add one core console registry and execution grammar shared by `fury`, `furye`, automation, and generated documentation.
- Expose live rendering, streaming, and GI controls at explicit game-thread safe points.
- Make capture available only when the process was launched through an armed gfxrecon session.
- Replace the offline GPU Capture Profiler with gfxrecon capture/replay/open actions.
- Preserve Tracy, `--gpu-dump`, RHI readbacks, normal Play, and existing shadow preview ownership.
- Make the general Profiler table-driven and easier to scan.

**Non-Goals:**

- No Metal capture, macOS Vulkan capture, Android capture, or replacement of Tracy.
- No runtime RHI/backend switching and no attaching capture layers to an already-running uninstrumented process.
- No removal of `GpuDump`; render tests still consume its diagnostics.
- No live editing of GI bake-only parameters or arbitrary scene serialization from console experiments.
- No reproduction of Unreal's config/ini system or render-thread shadow-value machinery beyond Fury's needs.

## Decisions

### 1. Core registry with UE-style semantics, not UE's full infrastructure

Add a core `ConsoleManager` with a unified name map and RAII registration objects:

- `ConsoleVariable<T>` owns a bool/int/float/string value.
- `ConsoleVariableRef<T>` binds only static/process-lifetime primitive storage.
- `ConsoleVariableAccessor<T>` uses getter/setter callbacks for `Scene::Active`, `Pipeline::Active`, streaming managers, and other replaceable objects.
- `ConsoleCommand` owns an argument-list callback.

Every descriptor contains canonical lowercase name, kind, explicit group, nonempty one-line help, default text, flags, and `LastSetBy`. Flags distinguish read-only, startup-only, and runtime-reconfiguring entries. Supported `SetBy` priorities are constructor, environment, command line, code, and console; lower-priority writes are rejected and `SetWithCurrentPriority` preserves the existing source. Duplicate names fail loudly in development builds. Registry enumeration snapshots descriptors under a lock, then sorts without holding the lock.

Use UE's user-facing grammar:

- `name` prints the value and source.
- `name value` validates, sets, and echoes the resulting value.
- `name ?` or `help name` prints help, type, default, current value, and flags.
- `command args...` executes an action.
- `console.list [filter] [group]` lists commands and variables grouped by explicit group, then case-insensitive name with a case-sensitive tie-break.

Malformed values and out-of-range values leave the old value untouched. Unknown input returns `Unhandled`; the existing editor Console tries native dispatch first and falls back to its Lua handler for compatibility. The `~` overlay accepts only native commands.

### 2. Apply console work on the game thread before frame gather

The console UI enqueues submitted lines. The engine drains them on the game thread before `DeferredPipeline::GatherFrame`. Accessor setters update existing scene/pipeline state before the frame packet snapshots it. Resource/render-thread work uses existing render dispatch mechanisms rather than direct cross-thread writes. Console-owned values are game-thread values; no lock-free global render-thread reads are introduced.

The `~` overlay lives in shared GUI code, not `WITH_EDITOR`, so both executables get it by default. Grave-accent toggles a bottom input strip, which takes focus on opening. Enter submits, Escape closes, Up/Down navigate history, and Tab completes a unique name or lists candidates. A compact output region above the input shows recent results. Existing text fields retain keyboard priority while the overlay is closed. Headless automation uses the same dispatcher through a native/Lua `Console.Execute` hook.

### 3. Cover feature families through stable CVars and generic commands

Initial rendering coverage includes:

- `r.csm`, `r.csm.split` (active cascade count, 1..4), `r.csm.splitBlend`, `r.csm.mapSize`, and `r.csm.far`.
- `r.hdr`, `r.clustered`, `r.clusterLod`, `r.clusterLod.error`, `r.visibility`, `r.visibility.threshold`, and `r.vegetation.prez`.
- Shared debug switches for light/mesh/custom/octree bounds, LOD colors, and the editor grid.
- `r.effect <name> [0|1]` and `r.effect.param <name> <uniform> <value>` for postprocess chain toggles and tuning without registering scene-dependent names statically.

Add the active cascade count to `RenderSettings`; the existing four-split storage remains the upper bound and consumers use only the active count. Console changes are session-local and do not implicitly save scenes.

Streaming coverage includes enable/disable, pause, force-full-detail, pool sizes, promotion/eviction thresholds, dwell, hidden grace, and flush. Live enable/disable goes through `AssetStreamingRuntime::Configure` at the frame safe point; pool resizing uses the eviction-aware manager path. These operations must be ASAN-tested because they tear down or reconfigure workers.

GI coverage includes a global `r.gi` gate plus `r.gi.skyOcclusion` and `r.gi.debug` overrides. These affect gather/shading only and do not rewrite volume components or trigger a bake.

### 4. Generate docs from static registry metadata

Add a process-level `--console-doc <path>` mode that initializes static registration without creating a window and writes a deterministic Markdown snapshot. It contains name, kind, group, type, default, help, and flags; current values and `LastSetBy` stay interactive-only. Generic commands document their argument patterns. Wire it into the existing post-build doc-generation flow and check in `docs/CONSOLE_API.md`. Repeating generation on the same build must be byte-identical.

### 5. Pin and isolate gfxrecon tools

Use `FetchPinnedArchive.cmake` with `FURY_GFXRECON_VERSION=v0.1.3`, platform archive selection, and these release SHA-256 values:

- macOS arm64: `9cc2974e769740656220c0bb12f889c459932aa4d8cc6cf58425f4bfb7945366`.
- Windows x64: `53150bfef74c9948b2a8ca1d6d6fa1186a58ff4d680bf097dd5bbbbab8ea2155`.

Keep downloaded payloads ignored and stage the CLI plus GUI bundle beside the executables. Support explicit home/CLI/GUI overrides. Discovery validates `doctor desktop` and the selected backend before a session starts; normal engine startup does not spawn the tool.

### 6. Use a launch wrapper as the capture trust and discovery boundary

Add `tools/gfxrecon_session.py` as the documented startup command. It:

1. Allocates a fresh session directory and managed tool-settings directory.
2. Sets `FURY_GPU_CAPTURE_SESSION` to the absolute session path for the controller and its child.
3. Runs `gfxrecon-cli capture desktop` with literal argument arrays, the requested API/frame count, and no `--close-app`.
4. Tees controller JSONL to `<session>/events.jsonl` while preserving console output.

The engine's capture client starts only when that variable names a valid session. It reads new JSONL records incrementally, waits for `armed`, writes unique request files atomically into the advertised inbox, and matches completion/failure by request ID. It never derives session state from OpenGL's private `.opengl` directory. `gpucapture [request-id]`, `gpucapture.status`, `gpucapture.stop`, and `gpucapture.open [path]` share this client. Stop writes the advertised stop file and leaves Fury running. Without an armed session, `gpucapture` prints the required startup command and does nothing.

This makes capture unavailable and zero-cost in ordinary launches. An armed OpenGL session can still consume history disk space and interception overhead; that is an explicit opt-in trade-off.

### 7. Editor capture UI consumes the same state machine

The menu-bar Capture button appears immediately before Play only while a compatible session is armed. Clicking it calls the same `gpucapture` path as the console. While recording, the button shows progress and cannot submit a duplicate. A completed capture opens a result dialog with Open Folder, Open in gfxrecon-gui, and Close. Open Folder reveals the trace; Open in GUI uses the v0.1.3 `--open` argument and the managed settings directory. Failures show the controller's error and preserve diagnostics. Runtime-only `fury` logs the same completion information without editor UI.

### 8. Reorganize Profiler without changing preview ownership

Use three tabs: Perf, Streaming, GBuffer.

- Perf keeps the FPS plot and puts all scalar metrics, camera values, LOD histogram, and octree counters into a two-column table.
- Streaming keeps its controls above pool-utilization progress bars, a summary table, and a virtualized per-asset table with type, name, residency/LOD, and byte counts; remove the fixed small display cap.
- GBuffer retains its existing previews and adds a shadow section containing the light selector, empty/culled placeholders, and all existing directional/spot/point previews. CSM remains controlled from Settings and `r.csm`.
- Clicking a metric or asset row copies a stable `name: value` representation and shows a brief copied tooltip. Read-only rows do not become editable controls.

Remove `EditorGpuProfilerWindow`, its menu/Lua/CLI entry points, fixture, and dedicated UI test. Retain `GpuDump`, its diagnostics, and generic readbacks.

## Risks / Trade-offs

- [Scene or pipeline lifetime changes invalidate an accessor] -> Resolve active objects at execution time, return a clear unavailable error, and test scene switches.
- [Streaming reconfiguration races workers or the render thread] -> Reconfigure only at the frame safe point and run focused ASAN/idle/shutdown tests.
- [A CVar and an existing UI/env control diverge] -> Route both through the same setter and priority model; do not add a second independent switch.
- [Armed OpenGL history grows to 4 GiB or slows the app] -> Capture is launch-opt-in, document the limit, expose status/stop, and never arm in a normal launch.
- [Global gfxrecon settings select stale tools] -> Use a managed settings directory and validate `doctor desktop` before launch.
- [Windows Vulkan behavior differs from macOS OpenGL] -> Keep host-specific smoke tests and do not claim Windows validation from macOS evidence.
- [Generated docs omit dynamically named effects] -> Document stable generic commands and registry metadata rather than scraping current scene state.
- [Removing the legacy viewer breaks diagnostic tests] -> Delete only viewer dependencies; retain `GpuDump` and run the cluster render lanes that consume it.

## Migration Plan

1. Land the registry/overlay/docs with existing UI behavior intact.
2. Move existing switches and tuning controls to shared setters, then add streaming/GI coverage.
3. Add tool download, launch wrapper, capture client, and real capture smoke tests.
4. Reorganize Profiler and move shadows into GBuffer.
5. Remove the legacy GPU Capture Profiler and `--gpu-profiler`; migrate docs to `gfxrecon_session.py`, `gpucapture`, and `--gpu-dump` for the remaining low-level diagnostics.
6. Rollback can disable the launch wrapper and restore the legacy viewer without affecting scene formats. Console experiments are not serialized, so no data migration is required.

## Open Questions

None for the proposed scope. Native Windows OpenGL/Vulkan acceptance remains a validation task, not an unresolved design decision.
