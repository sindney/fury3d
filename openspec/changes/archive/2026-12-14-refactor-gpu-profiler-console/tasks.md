## 1. Core console registry

- [x] 1.1 Add `ConsoleManager`, descriptor metadata, RAII owned/reference/accessor variables and commands, duplicate rejection, source priorities, and locked snapshot enumeration.
- [x] 1.2 Implement UE-style get/set/help/command parsing, strict typed validation, `Unhandled` fallback, and `SetWithCurrentPriority`.
- [x] 1.3 Add deterministic `console.list [filter] [group]` output and native tests for registration lifetime, parsing, priorities, sorting, and unavailable accessors.

## 2. Console execution surfaces and documentation

- [x] 2.1 Queue overlay submissions on the game thread before frame gather, expose `Console.Execute` to Lua/headless tests, and route the existing editor Console through native dispatch before Lua fallback.
- [x] 2.2 Implement the shared `fury`/`furye` grave-accent bottom overlay with focus, recent output, history, completion, Escape handling, and normal keyboard-routing restoration.
- [x] 2.3 Add headless `--console-doc <path>` Markdown generation, post-build regeneration, checked-in `docs/CONSOLE_API.md`, and deterministic/no-window tests.

## 3. Rendering console coverage

- [x] 3.1 Add accessor-backed render settings and CSM controls, including active cascade count 1..4 in gather, shadow rendering, and cascade selection; keep split blend, map size, and distance validated.
- [x] 3.2 Register HDR, clustered lighting, cluster LOD/error, visibility/threshold, vegetation pre-Z, and shared debug-switch variables through existing setters.
- [x] 3.3 Add `r.effect` and `r.effect.param` for registered postprocess chain effects and uniforms, with unavailable/invalid-effect diagnostics.
- [x] 3.4 Route existing editor checkboxes/overlays through the same setters and add Lua/render tests for console-to-UI state and single-threaded/render-threaded application.

## 4. Streaming and GI console coverage

- [x] 4.1 Register streaming enable, pause, force-full-detail, pool sizing, thresholds, dwell, hidden-grace, and flush commands through validated runtime/manager APIs.
- [x] 4.2 Test live streaming disable/re-enable, resize, flush, idle, scene switch, and shutdown under ASAN with worker/render-thread activity.
- [x] 4.3 Add global `r.gi`, `r.gi.skyOcclusion`, and `r.gi.debug` gather/shading overrides without modifying components or bake settings, and test baked/no-volume scenes.

## 5. gfxrecon acquisition and launch

- [x] 5.1 Add pinned v0.1.3 archive download with platform SHA-256 verification, ignored payload directories, CLI/GUI staging, and explicit tool path overrides.
- [x] 5.2 Add `tools/gfxrecon_session.py` with fresh sessions, isolated tool settings, literal argv forwarding, `FURY_GPU_CAPTURE_SESSION`, JSONL teeing, and no default app close.
- [x] 5.3 Implement `doctor desktop` discovery/validation and actionable unsupported/missing-tool errors without spawning gfxrecon during ordinary engine startup.

## 6. Runtime capture client and editor workflow

- [x] 6.1 Implement incremental JSONL session tracking, atomic unique request publication, completion matching, artifact/asset validation, status, stop, and error handling with fake-controller native tests.
- [x] 6.2 Register `gpucapture`, `gpucapture.status`, `gpucapture.stop`, and `gpucapture.open`, including the no-session relaunch guidance and runtime completion logging.
- [x] 6.3 Add the conditional menu-bar Capture button immediately before Play, active-request gating, result/failure dialog, folder reveal, and GUI launch with `--open` and managed settings.
- [x] 6.4 Add UI automation for conditional Capture placement, duplicate prevention, completion/failure dialogs, and unchanged Play behavior using a fake session.
- [x] 6.5 Run the packaged macOS OpenGL smoke test against `fury` and `furye`: two captures, app survival after stop, frame replay, selected-draw replay, and direct GUI open; retain JSON/PNG evidence.
- [x] 6.6 Run native Windows OpenGL/Vulkan acceptance on 2026-12-15 after the 2026-12-14 deferral: two captures, app survival after stop, frame replay, selected-draw replay, and direct GUI open for `fury` and `furye`, with host-specific JSON/PNG evidence under `test-artifacts/refactor-gpu-profiler-console/windows/`.

## 7. Profiler reorganization

- [x] 7.1 Move all Perf scalar, camera, LOD, and octree metrics into a Metric/Value table and implement click-to-copy rows while retaining the FPS plot.
- [x] 7.2 Add the Streaming tab with controls, pool-utilization progress bars, summary table, and virtualized all-asset table including stable row-copy output; remove streaming diagnostics from Perf.
- [x] 7.3 Move the light selector, placeholders, and all per-light previews into the GBuffer tab, keep the CSM toggle in Settings sharing state with `r.csm`, and preserve texture lifetime/render jobs.
- [x] 7.4 Update `profiler_tabs` UI automation for tab order, table contents, clipboard copies, all-asset listing, combined GBuffer/shadow previews, and selection persistence.

## 8. Legacy removal, documentation, and verification

- [x] 8.1 Remove `EditorGpuProfilerWindow`, its Window menu/Lua bindings/startup `--gpu-profiler` parsing, CMake entries, dedicated fixture/UI test, and obsolete viewer documentation while retaining `GpuDump`, RHI readbacks, and Tracy.
- [x] 8.2 Update CLI, console, profiler, gfxrecon, and test documentation with capture-off defaults, startup wrapper examples, host/API support, capture history limits, generated console docs, and `--gpu-dump` migration guidance.
- [x] 8.3 Run native console tests, Lua/headless suites, editor UI automation, cluster render lanes that consume `GpuDump`, and normal-launch checks proving no controller/layer/capture UI is active.
- [x] 8.4 Run the full affected verification set on `build-asan/`, review generated/capture artifacts for untracked build pollution, and record remaining native Windows or user visual-acceptance work explicitly.
