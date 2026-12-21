# add-window-platform-abstraction - final verification evidence

Recorded 2026-12-21 on macOS arm64 (Apple M4 Pro). All 32 tasks are complete, including available-host interactive acceptance.

## Provenance and dependencies

- Base: `master` @ `5e29258`, plus the window-platform change.
- SDL2: `release-2.30.5`, commit `2eef7ca475decd2b864214cdbfe72b143b16d459`.
- ImGui SDL2 backend: `v1.92.8`, commit `8936b58fe26e8c3da834b8f60b06511d537b4c63`.
- Native validation build: `build-sdl`, runtime `/tmp/fury-sdl-bin`, both SFML and SDL compiled. SFML remains the default.
- ASAN build: `build-asan`, runtime `/tmp/fury-asan-bin`.
- Existing `examples/fury*` binaries were preserved. Isolated runtimes use `Resource`, `Projects`, and `Cache` symlinks to `examples/` where executable-relative assets require them.
- `git diff --check`, staged diff check, and `tests/check_engine_ascii.py` pass.

Detailed records: `baseline.md`, `verification-sfml.md`, and `implementation-sdl.md`.

## 1. SFML migration and lazy graphics (tasks 1-3)

- Native headless: 43 pass, 1 expected `ui_saved_scene_verify` skip, 0 fail.
- Full CTest: 35/35 (33 pass, 2 expected MoltenVK indirect skips).
- Canonical platform tests pass all five suites: full Lua key mapping, invalid keys/buttons, focus reset/one-shot cursor seeding, logical/drawable sizes, null input, and disconnected joystick defaults.
- OpenGL HDR-off/on semantics and temporal checks pass. Same-session A/B against the pre-change binary is pixel-identical for HDR-on and within the known campfire jitter for HDR-off. Checked-in baselines retain the previously documented smoke/HUD `frac_gt_8` drift.
- Metal and Vulkan frame-40 captures pass with render threading on/off and no GL context creation or GL loading.
- Forced non-GL failure logs the ordered fallback sequence and produces valid OpenGL frames identical to the normal OpenGL reference.
- Evidence: `test-artifacts/window-sfml-migration/`.

A non-GL legacy unbind crash was fixed by guarding `GLUnbindGeometry` when no GL context is loaded. The failed paths were rerun and passed.

## 2. SDL implementation and input (tasks 4.1-4.6, 5.1)

- SDL event translation tests pass all 101 key mappings, invalid native keys, all five mouse buttons, precise/flipped wheel values, multi-codepoint UTF-8 and round trips, key repeat, focus, enter/leave, both SDL resize event forms, display change, and close.
- `sdl-input-smoke` passes real SDL window/event-queue checks for key repeat/modifiers, Unicode, focus, resize/display changes, logical/drawable sizes, cursor warp/visibility/grab calls, UTF-8 clipboard, and RmlUi capture/background behavior.
- SDL OpenGL and render-thread handoff smoke passes.
- SDL Metal and Vulkan standalone visibility smokes pass without GL contexts.
- SDL editor/OpenGL startup and clean shutdown pass.
- Unknown backend and compiled-out backend selection warn and fall back to SFML.

macOS SDL uses a 1x backbuffer like SFML rather than opting into a 2x Retina backbuffer. SDL Metal helpers remain alive through RHI destruction. ImGui platform windows are destroyed before SDL2 backend shutdown.

## 3. SDL headless suite (task 5.2)

`FURY_WINDOW=sdl` native headless result: **43 pass, 1 expected skip, 0 fail**, including joystick, scene/physics, RmlUi layout, pak, and streaming tests.

Evidence: `test-artifacts/window-sdl-parity/headless/summary.json`.

## 4. SDL/SFML OpenGL parity (task 5.3)

Both use the same SDL-enabled binary and 1280x720, frame-40 scenario. Semantic and temporal checks pass. The only checked-in baseline breach is the pre-existing smoke/HUD `frac_gt_8` drift documented in `baseline.md`.

| Capture | SDL vs SFML mean abs diff | Max diff | `frac_gt_8` | Verdict |
| --- | ---: | ---: | ---: | --- |
| HDR off, render thread on | 0.01027 | 8 | 0.000000 | Pass |
| HDR on, render thread on | 0.00000 | 0 | 0.000000 | Pixel-identical |
| HDR off, render thread off | 0.05264 | 40 | 0.001460 | Pass |
| HDR on, render thread off | 0.00000 | 0 | 0.000000 | Pixel-identical |

Evidence: `test-artifacts/window-sdl-parity/render-sdl-1x/`, `render-sfml-1x/`, and `rt0/`.

## 5. SDL non-GL scenes and resize (task 5.4)

Full `feature_hdr_on` scenes render through SDL Metal and SDL Vulkan with clean shutdown. Programmatic resize to 960x540 succeeds:

- Metal, render thread off: 960x540 capture.
- Metal, render thread on: 960x540 capture.
- Vulkan, render thread off: 960x540 capture.
- Logs contain `WINDOW_RESIZE_OK backend=<metal|vulkan> size=960x540` and no GL context creation.

Both SDL resize event forms are translated. Metal applies the packet backbuffer size and layer sync on the rendering thread, preventing a stale native drawable query from overriding the newer size.

Evidence: `test-artifacts/window-sdl-parity/non-gl/`.

## 6. Forced fallback (task 5.5)

With `FURY_WINDOW=sdl FURY_FORCE_NONGL_FAILURE=1 --rhi=metal`, both threading modes produce valid 1280x720 OpenGL frames and clean exits. Logs show, in order:

1. Forced non-GL device failure.
2. Fallback to OpenGL.
3. SDL native OpenGL context created.
4. GL functions reloaded.
5. `RHI backend: opengl`.
6. Frame captured at frame 20.

Evidence: `test-artifacts/window-sdl-parity/sdl-fallback-rt0.{log,png}` and `sdl-fallback-rt1.{log,png}`.

## 7. Soak and ASAN (task 5.6)

- Five consecutive `sdl-input-smoke` runs pass.
- Three OpenGL and three Metal startup/render/shutdown runs pass in each threading mode.
- ASAN event tests, live input, OpenGL and Metal scenes in both threading modes, threaded Metal resize, and forced context recreation all exit cleanly with no sanitizer report.
- `detect_leaks` is unsupported by this macOS ASAN runtime; those unsupported invocations were discarded and the lanes rerun with address/lifetime checks enabled.

Evidence: `/tmp/fury-sdl-build/sdl-input-soak-*`, `sdl-startup-*`, and `asan-*.log`.

## 8. Final regression (tasks 6.1 and 6.2 automation)

SFML:

- Headless: 43 pass, 1 expected skip, 0 fail.
- Editor UI: all 3 entries pass, plus saved-scene verification.
- Full CTest: 37/37 (35 pass, 2 expected MoltenVK indirect skips).
- Metal resize: 960x540 capture passes.
- OpenGL parity is covered in section 4.

SDL:

- Editor UI: all 3 entries pass, plus saved-scene verification. This covers injected text editing, viewport picking, editor integration, and render-thread shutdown.
- Live input, non-GL, fallback, and ASAN results are above.

Evidence: `test-artifacts/window-sdl-parity/final-sfml-*`, `final-sdl-ui/`, and `/tmp/fury-sdl-build/ctest-final.log`.

## 9. Readiness for follow-on consumers

The native window backends expose the follow-on WebGPU/Emscripten prerequisites:

- Backend-neutral `PlatformWindow`, `PlatformGLContext`, `WindowCreateDesc`, `PlatformEvent`, and `NativeWindowDesc` types. SFML/SDL types do not cross public engine, editor, UI, or RHI boundaries.
- Win32/Cocoa/X11 native handles and optional Cocoa Metal view/layer descriptors. SDL Metal helper ownership extends through RHI surface destruction.
- RHI-selected non-GL windows with no dormant GL context, OpenGL proc loading and thread handoff, and tested context recreation on fallback.
- Game-thread logical/drawable snapshots and render-thread surface sizing without SFML, SDL, or AppKit getters.
- Deterministic `--window`/`FURY_WINDOW` selection, stable Lua numeric input compatibility, and `SDL_MAIN_HANDLED` entry-point handling.

This is sufficient for the native WebGPU surface consumer to use `RHIWindowInfo.NativeWindow`. The later Emscripten change can supply its SDL build/configuration without introducing another engine event boundary. Browser export and WebGPU themselves were not implemented or claimed by this change.

## 10. Interactive acceptance (task 6.2)

On 2026-12-21 the USER opened the SDL editor on macOS and confirmed that the
SDL window works correctly. This closes the available-host interactive
acceptance item, alongside the passing SDL editor UI automation and live input
smoke.

A native Windows build and Windows-specific IME/pre-focus behavior were not
exercised in this environment. Physical gamepad mapping and multi-monitor DPI
transitions were not separately demonstrated. These remain host coverage
limitations, not open implementation tasks.
