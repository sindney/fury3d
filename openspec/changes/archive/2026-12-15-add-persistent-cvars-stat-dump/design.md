## Context

The native console already supplies typed variables, commands, source priorities, fuzzy completion, Lua dispatch, safe-point execution, and generated documentation. The remaining gaps are persistence, startup-only option exposure, shared live diagnostics, and a game-visible log stream.

Current startup order creates the window and initializes the engine before executing Lua. Lua `Engine.run` then creates the RHI device, invokes `on_init` to create the scene/pipeline, and starts the render thread. Many render CVars need that scene/pipeline, while RHI and render-thread selection must be known before `on_init`. These are timing properties of the console values, not reasons to add settings-file code to each subsystem.

Existing streaming metrics are game-thread owned. Render counters are published from the render thread, but frame/pass timing is incomplete and primitive accounting is inconsistent for some draw paths. Pak mounts need a locked snapshot accessor. Scene counts can use the existing tree walk and `SceneCompare::Counts`. The editor's Streaming tab already contains the residency collector needed by `dump streaming`.

The core logger has one replaceable sink, currently owned by the editor after `on_init`. The game overlay has a separate 100-entry command-output deque. RapidJSON is already an engine dependency.

## Goals / Non-Goals

**Goals:**

- Load a versioned JSON CVar store before Lua, RHI, and render-thread startup decisions.
- Let startup-read-only CVars accept settings, Lua startup options, environment, and command-line input, while remaining read-only to runtime code and console users.
- Keep all file parsing, precedence, deferred application, and persistence in the console settings layer. Subsystems consume ordinary CVar values only.
- Autosave interactive runtime-CVar edits, preserve unknown/unapplied entries, and make saves deterministic and atomic.
- Provide one stat-panel implementation and typed metric rows shared by every `stat` command.
- Provide deterministic log-based dumps with detailed asset/residency listings.
- Fan out the existing log stream to editor and game console buffers without requiring producers to use a new API.
- Replace the editor Profiler's Streaming tab and expose startup CVars in generated documentation.

**Non-Goals:**

- No runtime RHI switching or render-thread enable/disable.
- No migration of unrelated IslandGame options such as mouse sensitivity; only its RHI startup setting moves in this change.
- No new scene/pak serialization format, central asset database, process-wide RSS profiler, or backend-neutral GPU timestamp system.
- No stat panels containing per-asset lists, editable controls, persisted open/closed state, or user-repositionable windows.
- No automatic CVar settings load in offline/headless CLI subcommands that do not initialize the engine.

## Decisions

### 1. Use a physical JSON file with canonical string values

Use `Saved/Config/Console.json` beneath the launch working root captured by `FileUtil::GetAbsPath`, not `Scene::GetWorkingDir` and not `AssetBackend`. Direct file streams avoid pak reads resolving to one location and loose writes resolving to another. `FURY_CONSOLE_CONFIG` overrides the path; `FURY_CONSOLE_CONFIG=off` disables loading and saving for isolated automation.

```json
{
  "version": 1,
  "variables": {
    "r.csm.split": "3",
    "r.renderthread": "1",
    "r.rhi": "metal"
  }
}
```

Names are canonical lowercase registry names. Values are canonical strings passed through the same strict bool/int/float/string parsers as console input. This preserves string values and float round trips without a second type conversion scheme. RapidJSON writes sorted keys and stable whitespace. Unknown, unavailable, and invalid entries remain in the in-memory map and subsequent saves so a version mismatch or temporary unavailable system does not erase user configuration.

Malformed JSON logs an error and leaves defaults active without aborting startup. Valid entries in a structurally valid file apply independently; unknown names, type errors, validation failures, and unavailable values are logged by name. Version mismatches are rejected without rewriting the file.

JSON is preferred over an INI parser because RapidJSON is already present, the schema is versionable, and string escaping is defined. A new INI parser would add code without improving the flat CVar use case.

### 2. Add explicit settings and Lua startup sources

Extend source priority to:

`constructor < settings < lua < environment < commandline < code < console`

The `lua` source is reserved for startup options passed to `Engine.run`, not arbitrary runtime Lua console execution. Existing hardcoded CLI/environment resolution writes startup CVars at their existing priority. Therefore CLI and environment beat Lua, Lua beats JSON, and later code/console writes retain their current behavior for ordinary runtime CVars.

CLI values are launch overrides and are not automatically copied into JSON. Interactive successful writes to ordinary variables update the persisted map. Programmatic `code` writes do not autosave.

### 3. Add a startup-read-only variable registration type

Add `ConsoleStartupReadOnlyVariable<T>` (owned storage, reference, and accessor variants as needed). Registration marks the descriptor `startup-only,read-only`, but its setter distinguishes it from an absolutely read-only variable:

- During the console-owned startup window, `settings`, `lua`, `environment`, and `commandline` writes are accepted and validated.
- `code` and `console` writes are rejected with a read-only startup message.
- After the startup window closes, reload/reapply does not mutate these values. Editing JSON changes the next launch, not the active backend or thread mode.

Register `r.rhi` as a string validated against the platform support matrix and `r.renderThread` as a bool; generated docs show the canonical name `r.renderthread`. RHI/render-thread resolution consumes these CVars, while existing `--rhi`, `--render-thread`, environment, and Lua `Engine.run` options feed them. Editor ini remains a lower-priority legacy fallback when no JSON value exists. Headless tools continue forcing their documented backend/thread behavior without persisting it.

A next-run settings operation, exposed as `console.setstartup <name> <value>` and `Console.SetStartup(name, value)` in Lua, validates and updates JSON without changing the active startup-read-only value. IslandGame's RHI options control uses this operation and keeps its restart hint. `console.reset` on a startup-read-only name removes its next-run override without pretending to switch the active system.

### 4. Centralize early application and one deferred retry

After core logging and native console registration, `ConsoleSettings` loads and applies JSON during `Engine::Initialize`, before Lua and before RHI/render-thread resolution. Startup-read-only values therefore exist before their consumers need them.

Scene-backed accessors can legitimately reject this early write because no scene/pipeline exists. The settings layer retains every not-yet-applied raw value and retries it once immediately after Lua `on_init`, before GUI initialization and the first frame. It does not retry every frame. The retry is generic registry work driven by the saved map; streaming, render settings, RHI, and other systems receive no file-specific hook and do not need to know the source of a change.

The startup window closes after this deferred pass. Later scene replacement does not implicitly reapply the file; `console.reload` is the explicit operation for applying current settings to available ordinary runtime CVars. Higher-priority code/console values are not silently overwritten by reload. A user-invoked reload applies with console priority and then records the value's origin as `settings`; startup-read-only entries remain unchanged until next launch.

### 5. Persist only explicit user overrides and coalesce disk writes

The settings map contains explicit overrides, not a snapshot of every registered variable. A successful interactive variable set updates its canonical value from `GetValue`. Failed validation, unavailable setters, lower-priority rejections, commands, and programmatic code writes do not dirty the store.

Dirty writes are coalesced to frame end and flushed on orderly shutdown. `console.save` forces an immediate flush. Writes use a sibling temporary file plus rename; failure leaves the active CVar value intact, logs the persistence error, and retains the dirty state for a later save. `console.reset <name>` restores the descriptor default for an ordinary variable, removes the override, and saves. Reload preserves unknown entries and only changes values explicitly present in the file.

### 6. Register real multi-word commands

Register canonical command names `stat streaming`, `stat rendering`, `stat pak`, `stat engine`, `stat memory`, `dump memory`, `dump streaming`, and `dump pak` in the existing namespace with groups `stat` and `dump`. The dispatcher uses the longest matching command-name prefix, so these remain ordinary descriptors rather than one opaque `stat` callback with hidden subcommands.

Help, `console.list`, fuzzy completion, Lua `Console.Execute`, and generated documentation all use the same descriptors. Completion accepts a selected multi-word command as a complete name and does not treat its space as an argument boundary. Unknown stat/dump names return the normal unknown-command result.

### 7. Use typed metric snapshots and one overlay renderer

A shared diagnostics registry maps each stat command to a fixed panel descriptor and a game-thread provider. Providers return typed rows: integer, text, bytes, duration seconds, or rate. Common formatting produces:

- Bytes: KiB below 1 MiB, otherwise MiB, using 1024-based units and fixed precision.
- Durations: ms below 1 second, otherwise seconds.
- Counts: locale-independent integers; unavailable values display `N/A`, never a misleading zero.

Providers snapshot their source and release locks before formatting or drawing. Game-thread providers read scene/streaming/pak state directly. Render-thread data arrives through the existing frame-result mailbox or atomics; panels never call RHI functions or wait for the render thread.

Each panel has a fixed logical width and fixed descriptor-defined height, scaled with the UI. It uses a translucent dark background, a title, and aligned Metric/Value rows. Panels have no move, resize, docking, saved-position, or input-capture behavior. The host supplies the game screen or editor Viewport content origin; panels start at its top-left plus a fixed padding and stack vertically in activation order with a fixed gap. Closing one repacks later panels upward. Repeating its command toggles a panel off; opening/closing logs a one-line brief. Stat state lasts for the process only.

In the editor, a hidden Viewport suppresses drawing but does not close enabled panels. A headless/no-GUI stat invocation returns a clear unavailable error. The shared render call runs once after editor/post-render UI submission and before the game console overlay, so the console remains usable above stats.

### 8. Expose focused metric sets

`stat streaming` shows enabled/paused/force-full-detail state, shared or separate pool mode, configured/resident/base/in-flight/peak bytes, over-budget state, queued read/upload counts and bytes, deferred releases, and request/completion/promotion/eviction/cancellation/failure/stale counters. Shared-pool texture/mesh stats are shown once, never summed twice. It shows counts, not asset names.

`stat rendering` shows FPS, game-frame ms, last completed render-thread CPU ms, draw calls, primitives/triangles, executed pass count, meshes, skinned meshes, lights, and render-thread enabled state. Engine publishes game-frame timing and render CPU timing. Pass count means actually executed passes, including postprocess work, not merely configured pass records. Draw/primitive accounting is centralized at the RHI draw submission boundary so indexed, instanced, and indirect paths use consistent units. Indirect primitive counts come from command metadata; if a path cannot provide them, that row reports partial/unavailable rather than fabricating a total. GPU time remains `N/A` until a backend-neutral numeric API exists.

`stat pak` shows mounted pak count, total entry count, total uncompressed entry bytes, and boot-entry count. It does not list mount paths or entries. `AssetBackend` supplies a locked snapshot of `shared_ptr<PakFile>` mounts; path/entry inspection occurs after releasing the mount lock.

`stat engine` shows active-scene node and component counts plus fixed-row counts for static/skinned mesh components, instanced meshes, lights, cameras, particle systems, terrain, and other supported component categories. `SceneNode` gains a component-count accessor. All traversal is game-thread only.

`stat memory` shows tracked texture CPU/RHI bytes, streaming resident/base/in-flight bytes, loader pending/cache bytes, and active-scene resource counts. `BufferManager` gains byte-precision 64-bit atomic accounting/getters while retaining its old MB API. Rows name the scope of each total; the panel does not claim process RSS or complete backend allocator usage.

### 9. Make dumps deterministic log snapshots

Dump providers collect data first, release source locks, sort deterministically, then emit through `FURYI`/`FURYE`. They return a short completion summary for console command acknowledgement.

- `dump memory`: deduplicated loaded/active assets grouped in a fixed type order: textures, static meshes, skeletal meshes, materials, animation clips, particle assets, heightmaps/terrain, ocean assets, and probe-volume assets. Rows include stable name/path or id and known CPU/RHI bytes; unknown sizes are explicit. Empty groups print `(none)`.
- `dump streaming`: pool/configuration/counter summary followed by every active-scene streamed texture/mesh, sorted by type then canonical key. Reuse the editor Streaming tab collector and `Residency` data for desired/finest/resident LOD or mip, base/pending/failure state, committed CPU/RHI bytes, and error text.
- `dump pak`: one deterministic row per mounted pak with path, boot entry, entry count, and total uncompressed bytes. It does not dump every packaged file by default.

Dumps work without ImGui. Their full output goes to every configured log destination; a bounded console buffer can retain only the tail and marks dropped output.

### 10. Replace the single log sink with named fan-out

The logger supports named add/remove subscribers. It snapshots subscribers under its mutex, releases the mutex, then invokes them; subscribers must not recursively log. The game console and editor log register independent bounded rings immediately after `Log<0>::Initialize`, before settings loading and Lua `on_init`, so startup diagnostics are captured. Both use a 4096-entry bound and report dropped lines.

Interactive game/editor command submission logs the submitted line and its success/error result through the core logger exactly once. Existing direct Lua `Console.Execute` keeps its return-value contract; dump/stat implementations themselves use ordinary logging for their output/brief. `Editor.Log` routes through the same fan-out instead of bypassing stdout/file. No system calls `Console::AppendOutput` directly except the console log subscriber.

### 11. Replace rather than duplicate the Streaming tab

The Profiler retains Perf and GBuffer in that order. Perf keeps its current scalar table/copy behavior and GBuffer keeps all previews/shadow behavior. The Streaming tab, virtualized asset rows, and their clipboard rules are removed. Pause/full-detail/flush remain available through existing streaming CVars/commands, summary metrics through `stat streaming`, and detailed rows through `dump streaming`.

Update console/CLI/Lua/streaming documentation and UI automation accordingly. Regenerate `docs/CONSOLE_API.md` through the existing headless post-build flow.

## Risks / Trade-offs

- [Early scene-backed setters fail] -> Retain raw values in the console settings layer and retry once after `on_init`; log values still unavailable instead of adding subsystem-specific startup hooks.
- [A read-only startup CVar appears changeable through reload] -> Close the startup window explicitly and provide next-run `console.setstartup` semantics that leave active values untouched.
- [Lua/CLI precedence regresses] -> Add a distinct Lua startup source and native tests covering every layer for both `r.rhi` and `r.renderthread`.
- [Autosave rewrites user files often or loses unknown entries] -> Coalesce writes, use atomic rename, preserve the loaded map, and test malformed/unknown data round trips.
- [A log sink deadlocks or duplicates output] -> Invoke subscribers outside the log mutex, prohibit recursive sink logging, and route interactive responses through one helper.
- [Stats introduce races or frame stalls] -> Use game-thread snapshots and render-result/atomic publication only; never wait on the render thread for display.
- [Current triangle/draw counters are not comprehensive] -> Centralize accounting and label indirect totals partial when metadata is unavailable.
- [Fixed panels overflow a small viewport] -> Keep fixed sizes and clip at the viewport edge; do not add scrolling asset lists or dynamic resizing.
- [Large dumps exceed console history] -> Keep complete output in normal log destinations and mark dropped lines in the bounded UI buffers.
- [Memory metrics are mistaken for total process/GPU usage] -> Label every row with its accounting scope and display unknown totals as unavailable.

## Migration Plan

1. Add the settings manager, source priorities, startup-read-only registration, and tests with persistence disabled by default in automation.
2. Wire `r.rhi`/`r.renderThread` into existing startup resolution without changing CLI spellings or headless behavior.
3. On IslandGame startup, if JSON has no `r.rhi` and the legacy cfg has an RHI entry, import that value once into the next-run CVar store. Leave all unrelated cfg options untouched and stop writing new RHI values to the cfg.
4. Add diagnostics providers/panels and log fan-out, then replace the Profiler Streaming tab and update automation/docs.
5. Rollback is code-only: removing the integration leaves the JSON file inert. The old IslandGame cfg remains available for its unrelated options, and no scene or pak data is migrated.

## Open Questions

None. JSON is selected, startup-read-only values accept JSON/Lua/environment/CLI during startup only, stat panels are metric-only, and dumps use the existing log system.
