## Why

The built-in GPU Capture Profiler only inspects Fury's own frame dumps, while gfxrecon-gui now provides reusable capture, draw-level replay, and resource inspection for the engine's desktop GL/Vulkan workflows. The editor Profiler has also accumulated unrelated, hard-to-scan views, and runtime rendering/streaming/GI tuning currently lacks a consistent command interface.

## What Changes

- Add an always-available developer console to `fury` and `furye`, opened with `~` into a focused input field at the bottom of the screen.
- Add a UE-inspired registry for typed console variables and commands, including static-variable binding, compact in-definition help, deterministic list/search/group output, runtime get/set, and action commands.
- Cover the principal rendering switches and tuning values, including CSM (`r.csm`, `r.csm.split`), postprocessing, clustered/cluster/visibility rendering, streaming, and adaptive-probe GI controls. Values take effect at a documented safe point without requiring a rebuild.
- Generate a checked-in, deterministic console command/variable reference from the registry, following the Lua API doc-generation model.
- Acquire and stage gfxrecon-gui v0.1.3 as pinned, hash-verified prebuilt Windows x64/macOS arm64 tools, with explicit path overrides and actionable discovery errors.
- Add `gpucapture` and related session/status commands to both executables. Capture instrumentation SHALL be opt-in through a startup wrapper so ordinary launches pay no capture-layer cost. Support repeated, non-terminating OpenGL captures on Windows/macOS and Vulkan captures on Windows; unsupported host/API combinations report that they cannot capture rather than producing an invalid artifact.
- Show a Capture button immediately before Play when a compatible gfxrecon capture session is available. On successful completion, offer Open Folder and Open in gfxrecon-gui actions.
- **BREAKING:** Remove the built-in GPU Capture Profiler window, its Window menu entry, and the editor-only `--gpu-profiler` arguments. Retain `--gpu-dump` readbacks/render-graph output as low-level renderer diagnostics and retain Tracy as the CPU/pass-timing profiler.
- Reorganize the general Profiler into Perf, Streaming, and GBuffer tabs. Put Perf metrics and streaming diagnostics into clean tables, make metric rows click-to-copy, and move shadow-map selection/previews into GBuffer.
- **BREAKING:** Remove the standalone Shadows tab while preserving per-light shadow previews and empty/culling states in the GBuffer tab. CSM controls remain in Settings and through `r.csm`.

## Capabilities

### New Capabilities

- `runtime-console`: UE-inspired typed CVar/command registration and execution, the `~` console overlay in `fury`/`furye`, engine feature coverage, discoverability, and deterministic documentation generation.
- `gfxrecon-capture`: pinned gfxrecon-gui tool acquisition/discovery, supported capture-session workflows, console capture commands, editor Capture button, completion dialog, and GUI/folder launch actions.

### Modified Capabilities

- `rhi-abstraction`: Remove the requirement for an editor GPU Capture Profiler over `--gpu-dump` directories; capture analysis moves to gfxrecon-gui while RHI readbacks and frame dumps remain supported.
- `editor-shell`: Replace the current Profiler tab structure with table-based Perf and Streaming tabs plus a combined GBuffer/shadow-debug tab; define click-to-copy metric rows.
- `shadow-debug-per-light`: Relocate the shadow selector and per-light previews from the standalone Shadows tab into the Profiler GBuffer tab without changing shadow-texture ownership semantics. Keep the CSM toggle in Settings.
- `play-mode`: Add the conditional gfxrecon Capture button immediately before the existing menu-bar Play button without changing Play behavior.

## Impact

- Engine core, GUI/input handling, Lua-facing automation hooks, rendering pipelines, streaming, adaptive probe volumes, and editor UI.
- New console registry and generated documentation; existing Editor Console remains the general log window.
- `EditorGpuProfilerWindow` and its CLI/UI entry points are removed; `GpuDump`, RHI readbacks, and Tracy remain.
- CMake/tool staging, `FetchPinnedArchive.cmake`, gfxrecon test scripts, `.gitignore`, CLI/profiling documentation, and generated capture output locations.
- External dependency: `sindney/gfxrecon-gui` v0.1.3 prebuilt bundles. macOS local Vulkan replay/capture is not supported by this release; Metal capture is outside this change.
