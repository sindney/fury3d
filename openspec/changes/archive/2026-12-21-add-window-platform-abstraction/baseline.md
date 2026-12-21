# add-window-platform-abstraction - pre-change A/B baseline (task 1.1)

Recorded 2026-12-18 on macOS before any window-platform code changes were built or run.
No production code was edited, no binaries were rebuilt, and `tasks.md` task 1.1 remains unchecked.

## 1. Provenance and build configuration

- Repository: `/Users/sindney/Documents/git/furyengine/fury3d`
- Branch / commit: `master` @ `5e29258` (`feat(editor): add a GPU capture switch that relaunches through gfxrecon`, 2026-12-18 10:36:46 +0800).
- Tracked working tree: clean (`git diff` and `git diff --cached` empty before and after all runs).
- Untracked at baseline start: `openspec/changes/add-{window-platform-abstraction,webgpu-rhi,web-runtime-export}/`.
- Concurrent task-1.2 work: `tests/native/PlatformWindowTests.cpp` (14:47) and `engine/Fury/Platform/` (14:46-14:50) appeared in the shared working tree while this baseline ran, and `JoyInputUtil.{h,cpp}` / `InputUtil.h` were edited at 14:51 after all baseline captures finished. None of those concurrent edits were made or rebuilt by this task.
- Host: macOS 26.6.2 (Build 25G83, Darwin 25.6.0), arm64, Apple M4 Pro, 14 Jolt worker threads, Aqua GUI session available (`launchctl managername` = `Aqua`).
- Compiler: Apple clang 21.0.0 (`/usr/bin/c++`, target `arm64-apple-darwin25.6.0`), CMake generator `Unix Makefiles`.
- Build tree `build/CMakeCache.txt`: `CMAKE_BUILD_TYPE` unset, `FURY_RHI_METAL=ON`, `FURY_RHI_VULKAN=ON`, `FURY_WITH_ASAN=OFF`, `FURY_SHIPPING=OFF`, `FURY_WITH_DBG_OVERLAY=ON`, `FURY_WITH_SLANG=ON`, `FURY_WITH_TRACY=ON`, `FURY_WITH_TRACY_GPU=ON`, `FURY_WITH_GFXRECON=ON`, `FURY_RUNTIME_OUTPUT_DIR=.../examples`.
- ASAN build tree `build-asan/CMakeCache.txt`: `CMAKE_BUILD_TYPE=Debug`, `FURY_WITH_ASAN=ON`, `FURY_RUNTIME_OUTPUT_DIR=/tmp/fury-asan-bin` (not rebuilt for this baseline).
- Existing binaries used as-is (postdate the latest tracked source edit, `engine/Fury/Editor/Editor.cpp` at 10:25):

| Binary | mtime | SHA-256 |
| --- | --- | --- |
| `examples/fury` | 2026-12-18 09:54:46 | `9db5bd6c7247f02d70fa3ff7e4d8f7651943621d0875047906d7bdc0ed2691dd` |
| `examples/furye` | 2026-12-18 10:35:43 | `61a031f2699a42442eb44a604290588b35191ef696b758ad5e4fd5ca28d3f16e` |
| `examples/furye-cli` | 2026-12-18 10:35:47 | `8993de592586cf72c9100efa65977d701b8411327a0537b5416439300a61ce7e` |
| `examples/furye-ui-tests` | 2026-12-18 10:35:51 | `eac6e29a1ab14b4ba92bab5c8dcdfc9e7bb2646d9584e617073f70eae7169842` |

Artifact root for all runs below: `/Users/sindney/Documents/git/furyengine/fury3d/test-artifacts/window-baseline-20261218/` (gitignored). Normal `fury` runs rewrite the gitignored `examples/Log.txt`.

## 2. Native headless suite

Command (from repo root):

```bash
python3 -I tests/run.py run --lane headless \
  --artifacts /Users/sindney/Documents/git/furyengine/fury3d/test-artifacts/window-baseline-20261218/headless
```

Result: exit 0; **43 pass, 1 skipped, 0 fail** (44 selected; sum of test durations 179.0 s, `pak_pipeline` 50.4 s, `scene_archive_roundtrip_island` 31.7 s).
The single skip is `ui_saved_scene_verify`, which requires `editor-ui/saved_scene.json` produced by the UI lane and skips by design in a fresh headless-only directory. Running the UI lane into a shared artifact directory (section 3) plus `--filter ui_saved_scene_verify` passed.

Input/UI-adjacent headless tests passing: `joystick_smoke` (disconnected defaults), `game_ui`, `game_ui_smoke`, `game_ui_capture`, `game_ui_demo`, `game_ui_settings_persist`, `game_ui_slider_param`, `game_ui_spawn`, `game_ui_swim`, `game_ui_window`.

Artifacts:
- `test-artifacts/window-baseline-20261218/headless/summary.json`
- `test-artifacts/window-baseline-20261218/headless/logs/<test-id>.log`
- `test-artifacts/window-baseline-20261218/headless-runner.log`

## 3. Native CTest suite and editor UI lane

### CTest (CPU + GPU smokes)

```bash
ctest --test-dir build --output-on-failure
```

Result: exit 0; **34/34 passed (32 executed pass, 2 skipped with exit 77)** in 8.97 s.
Skipped (expected on MoltenVK, which lacks GPU-written indirect count / `drawIndirectCount`): `vulkan_indirect_smoke` (#29) and `vulkan_indirect_split_smoke` (#30).
Passed GPU smokes: `opengl_sh9_smoke`, `vulkan_sh9_smoke`, `metal_sh9_smoke`, `opengl_probe_volume_smoke`, `vulkan_probe_volume_smoke`, `vulkan_visibility_smoke`, `metal_probe_volume_smoke`, `metal_visibility_smoke`, `metal_indirect_smoke`, `metal_indirect_split_smoke`, plus all 22 CPU tests.

Log: `test-artifacts/window-baseline-20261218/ctest.log`

### Editor UI automation (injected ImGui IO, SFML window)

```bash
python3 -I tests/run.py run --lane ui \
  --artifacts /Users/sindney/Documents/git/furyengine/fury3d/test-artifacts/window-baseline-20261218/ui
python3 -I tests/run.py run --filter ui_saved_scene_verify \
  --artifacts /Users/sindney/Documents/git/furyengine/fury3d/test-artifacts/window-baseline-20261218/ui
```

Result: exit 0; `editor_ui_suite` (17 sub-tests, 0 failures in `editor-ui/junit.xml`, 31.7 s), `editor_ui_render_thread_smoke` (1.2 s), and `editor_ui_failure_artifacts` (expected exit 1, 1.1 s) all passed; follow-up `ui_saved_scene_verify` passed (0.5 s). This exercises synthetic picking, inspector text editing, console autocomplete, and file save/open against SFML, but does not inject native OS key/focus/IME events.

Artifacts: `test-artifacts/window-baseline-20261218/ui/{summary.json,editor-ui/junit.xml}`, `ui-runner.log`, `ui-saved-runner.log`.

## 4. OpenGL feature HDR-off/on capture references

Approved references live in `tests/baselines/opengl/feature_hdr_off.{png,json}` and `tests/baselines/opengl/feature_hdr_on.{png,json}` (with Metal counterparts in `tests/baselines/metal/`). Scenario config (`tests/render_scenarios.json`, `tests/lua/render_scenario.lua`): 1280x720, frame 40, `MainCamera`, time 12.500, animation 0.800, 37 particles, clustered off; plus a 4-frame temporal series at interval 4 checking fox/james/campfire motion and static tanks/title. Tolerances: `mean_abs_diff <= 1.0`, `max_abs_diff <= 64` (HDR off) / `96` (HDR on), `frac_gt_8 <= 0.004`.

Command (OpenGL, default render thread on):

```bash
python3 -I tests/run.py run \
  --filter render_feature_hdr_off_opengl --filter render_feature_hdr_on_opengl \
  --artifacts /Users/sindney/Documents/git/furyengine/fury3d/test-artifacts/window-baseline-20261218/render-opengl
```

Note: run each backend into its own `--artifacts` root. Running OpenGL and Metal filters together into one directory overwrites `render/feature_hdr_{off,on}.actual.png` because `render_baseline.py` keys output filenames by scenario only.

Context negotiation observed on this host: SFML requests 4.6 and negotiates `GL context 4.1` core (`Created: version = 4.1 ... core = true`), then selects `RHI backend: opengl`.

### Results

| Capture | Backend / thread | mean_abs_diff | max_abs_diff | frac_gt_8 | Baseline verdict | Temporal check |
| --- | --- | --- | --- | --- | --- | --- |
| `feature_hdr_off` | OpenGL, rt=1 | 0.2354 | 57 | 0.009546 | FAIL (`frac_gt_8` > 0.004) | PASS (fox 4.0756, james 1.9324, campfire 1.7021 move; tanks/title 0.0000 static) |
| `feature_hdr_on` | OpenGL, rt=1 | 0.3155 | 84 | 0.010879 | FAIL (`frac_gt_8` > 0.004) | PASS (fox 4.2555, james 2.4079, campfire 2.1742 move; tanks/title 0.0000 static) |
| `feature_hdr_off` | OpenGL, rt=0 | 0.2932 | 57 | 0.011500 | FAIL (`frac_gt_8` > 0.004) | not run (single capture) |
| `feature_hdr_on` | OpenGL, rt=0 | 0.3155 | 84 | 0.010879 | FAIL (`frac_gt_8` > 0.004) | not run (pixel-identical to rt=1: 0.0000 / 0 / 0.000000) |
| `feature_hdr_off` | Metal, rt=1 | 0.2932 | 57 | 0.011500 | FAIL (`frac_gt_8` > 0.004) | PASS (fox 4.1179, james 1.9502, campfire 1.6235 move; tanks/title 0.0000 static) |
| `feature_hdr_on` | Metal, rt=1 | 0.3155 | 84 | 0.010879 | FAIL (`frac_gt_8` > 0.004) | PASS (fox 4.3045, james 2.4236, campfire 2.0391 move; tanks/title 0.0000 static) |

`rt=0` OpenGL single captures used:

```bash
(cd examples && FURY_SCENARIO=feature_hdr_off FURY_RESOLUTION=1280x720 \
  ./fury ../tests/lua/render_scenario.lua feature_hdr_off --rhi=opengl --render-thread=0 \
  --screenshot <artifacts>/render-opengl-rt0/feature_hdr_off.actual.png --screenshot-frame 40)
# repeat with feature_hdr_on
```

### Pre-change drift analysis (A/B reference)

The checked-in OpenGL/Metal baselines (approved 2026-12-04) already fail `frac_gt_8` on this host before any window changes. Inspection of `feature_hdr_off.actual.png` vs `.expected.png` and the amplified `.diff.png` shows all scene geometry, lighting, shadows, and text layout matching; the diff is concentrated in:
1. The campfire smoke particle puff (`~700..900, 350..550`), which varies between runs; and
2. The top-right `OUTPUT` / `HDR OFF` overlay badge (`~1145..1235, 50..100`).

Mean error (0.24-0.32 vs 1.0 limit), max error (57/84 vs 64/96 limits), and all temporal region checks pass. This matches the previously recorded host baseline drift. For task 5.3 SDL vs SFML A/B comparison, compare SDL against the freshly captured SFML `feature_hdr_{off,on}.actual.png` from this baseline (same host/driver/session) in addition to the checked-in baselines, using the same semantic and temporal gates.

Artifacts:
- `test-artifacts/window-baseline-20261218/render-opengl/render/feature_hdr_{off,on}.{actual,expected,diff}.png`, `*.metrics.json`, `*.capture.log`, `*.series.png`, `*.series_cell{0..3}.png`
- `test-artifacts/window-baseline-20261218/render-metal/render/`
- `test-artifacts/window-baseline-20261218/render-opengl-rt0/`
- Combined-run overwrite example: `test-artifacts/window-baseline-20261218/render-feature/`

## 5. Non-GL (Vulkan / Metal) smoke availability on macOS

Vulkan uses the bundled portability ICD `examples/MoltenVK_icd.json` (`./libMoltenVK.dylib`, API 1.4.0, `is_portability_driver: true`). Metal uses the native MSL backend.

Commands (from repo root; exit 0 = pass, exit 77 = feature unavailable skip):

```bash
./examples/fury vulkan-visibility-smoke
./examples/fury metal-visibility-smoke
./examples/fury vulkan-indirect-smoke
./examples/fury metal-indirect-smoke
(cd examples && ./fury ../tests/lua/render_scenario.lua feature_hdr_off --rhi=vulkan \
  --render-thread=0 --screenshot <artifacts>/smokes/vulkan_feature_frame40.png --screenshot-frame 40)
```

| Smoke | Exit | Key output |
| --- | --- | --- |
| `vulkan-visibility-smoke` | 0 | `vulkan_visibility_smoke: mode=compat32-two-pass compatibilityLayer=1 depth=30000000 identity=0,129,258,387 PASS` |
| `metal-visibility-smoke` | 0 | `metal_visibility_smoke: mode=packed64 msl=3.1 resolve=uint32-pair indirect=2 resolved=3ecccccd00000181`, `resize=4x2 clear=8 PASS`, software/hardware cluster PASS |
| `vulkan-indirect-smoke` | 77 | `Vulkan indirect smoke: SKIP (required indexed indirect or first-instance support is unavailable)` |
| `metal-indirect-smoke` | 0 | `metal_indirect_smoke: frame=1 mode=gpu-encoded-icb-range gpuCount=2 id3=3 id7=3 id11=0 PASS` |
| Windowed `--rhi=vulkan` frame 40 | 0 | `Vulkan device: Apple M4 Pro`, `RHI backend: vulkan`, `SCENARIO_META ... backend=vulkan ...`, frame-40 PNG written and clean shutdown |

Artifacts: `test-artifacts/window-baseline-20261218/smokes/{vulkan-visibility-smoke,metal-visibility-smoke,vulkan-indirect-smoke,metal-indirect-smoke}.log`, `vulkan-feature-boot.log`, `vulkan_feature_frame40.png`.

Non-GL-to-OpenGL fallback baseline path: `Engine::InitGraphics` (`engine/Fury/Engine.cpp:324-350`) destroys a failed non-GL device/probe and retries `RHIBackend::OPENGL` in the same launch. Under the current design the SFML GL window/context already exists before `InitGraphics` (`examples/main.cpp:797-810`); lazy non-GL creation and context recreation are introduced in group 3 and must be re-verified here under both adapters.

## 6. Input, focus, and IME checklists (manual A/B gates)

Synthetic ImGui IO and headless Lua tests cannot deliver real OS key, focus, native-dialog, or IME events (synthetic OS clicks are also blocked on macOS). The following interactive checklists establish the SFML reference behavior (`--window=sfml`, current default) and the SDL acceptance gates (`--window=sdl` once group 4 lands). Repeat on Windows and macOS where indicated, with `--render-thread=0` and `--render-thread=1`.

Launch commands from `examples/`:

```bash
./fury ../tests/lua/render_scenario.lua feature_hdr_off --rhi=opengl --window=sfml
./furye Editor.lua --rhi=metal --window=sfml        # macOS editor
./fury Projects/ocean/ocean_island.bin IslandGame.lua --window=sfml
```

### 6.1 Keyboard and Lua key compatibility

References: `engine/Fury/LuaBindings.cpp:2655-2804`, `engine/Fury/Engine.cpp:452-485`.

- [ ] Lua `Key` table exports the exact existing numeric SFML ordinals for all 42 entries (A-Z, Num0-Num9, Space, LShift/RShift, LControl/RControl, LAlt/RAlt, Up/Down/Left/Right, Escape, Enter, Tab, Backspace); `MouseButton` exports Left/Right/Middle; `JoystickAxis` exports X, Y, Z, R, U, V, PovX, PovY. (Headless `joystick_smoke` covers disconnected defaults only.)
- [ ] Holding a key with key repeat enabled (`window.setKeyRepeatEnabled(true)`) updates gameplay movement continuously without double-toggling edge-triggered actions (Escape pause, backtick console, F2 rename).
- [ ] Modifier combinations (Cmd/Ctrl+S, Cmd/Ctrl+D, Cmd/Ctrl+Z, Shift+arrows in the scene-node picker) reach ImGui and RmlUi with correct shift/ctrl/alt/meta state.
- [ ] Typing in an editor text field then clicking the viewport restores WASD camera movement without stuck modifiers (`Gui::WantCaptureKeyboard` gate in `EditorWindows.cpp:3226`).
- [ ] With a physical gamepad connected (manual hardware check), button/axis reads match SFML; with no gamepad, all ids report disconnected and zero axes.

### 6.2 Focus bootstrap, focus round-trip, and native dialogs

References: `engine/Fury/Engine.cpp:269-281,409-446`, `InputUtil::ResetTransientInputState` (`InputUtil.cpp:154-162`), `platform-input` delta spec.

- [ ] Launch editor/runtime foregrounded: `input:GetWindowFocused()` is `true` before the first drag; the very first mouse drag in the editor viewport works without an alt-tab cycle (Windows `hasFocus()` bootstrap contract).
- [ ] Hold W (camera moves forward), alt-tab / Cmd-Tab away, release W while unfocused, return: camera does not keep sliding (`FocusLost` resets held keys/buttons/wheel and syncs cursor).
- [ ] On every focus-gain transition, cursor position is re-seeded from the live OS cursor, exactly one synthetic `OnMouseMove(mx, my)` fires at the seeded position, and `OnWindowFocus(true)` fires once.
- [ ] macOS editor: File -> Open (or Save), dismiss the native dialog with the pointer moved outside the viewport; the next click/viewport hover hit-tests at the actual pointer location (SFML `MouseEntered` after native dialog dismissal).
- [ ] Open developer console (backtick) and close it: transient key/mouse state resets on toggle so opening/closing the console does not leave a stuck movement key.

### 6.3 Mouse, wheel, cursor grab/warp, resize, and DPI

References: `engine/Fury/Engine.cpp:486-593,908-921`, `GameUI::HandleEvent` (`GameUI.cpp:319-367`).

- [ ] First-person look (`SetCursorGrabbed(true)`): on macOS, cursor disassociates and `CGGetLastMouseDelta` supplies smooth deltas with no snap-to-90-deg jump or edge recenter warp; on Windows/Linux, edge recenter warp drops >150 px spikes and skips the warp feedback event. Releasing grab restores a visible, normally positioned cursor.
- [ ] Vertical wheel scrolls editor panels and RmlUi lists in the expected direction; horizontal trackpad wheel maps to horizontal RmlUi wheel; per-frame wheel delta clears each frame.
- [ ] Drag-resize the window and toggle fullscreen/display scaling: render camera aspect updates (`OnWindowResized`), RmlUi context dimensions match the logical window size, and the swapchain/framebuffer matches drawable pixels on Retina (2x backing scale) without stretched UI or picking offsets.
- [ ] Move the window between a 1x external display and a 2x Retina display (macOS) or across 100%/150% Windows monitors: logical size, drawable size, and `gui_scale` remain consistent; viewport picking stays under the cursor.
- [ ] Close the window during active rendering under `--render-thread=1`: clean shutdown with no hang or use-after-free.

### 6.4 Unicode text and IME

References: `engine/Fury/Engine.cpp:447-451,455-466,1050-1058`, `GameUI.cpp:351-358`, `platform-input` delta spec.

- [ ] Windows with a Chinese (Pinyin) or Japanese IME active: type WASD and candidate-commit keys in editor text fields and RmlUi text inputs. No crash or memory corruption occurs (`VK_PROCESSKEY`/`VK_KANJI`/`Key::Unknown` rejected before indexing `m_KeyDown`), and the log emits at most one `rejected N invalid KeyPressed/KeyReleased events this frame` warning per affected frame.
- [ ] macOS with an IME (e.g. Pinyin or Japanese) active: composition text and committed Unicode characters reach the focused editor/RmlUi field without leaking composition keystrokes into gameplay movement.
- [ ] Enter/newline in a multiline RmlUi input inserts `\n` (`\r` normalized to `\n`); control characters below codepoint 32 other than newline are filtered out of `ProcessTextInput`.
- [ ] Non-ASCII paste/typing (accented Latin, CJK) renders and persists identically under SFML and SDL.

### 6.5 RmlUi and ImGui capture gating

References: `engine/Fury/GameUI.cpp:202-214,319-367`, `tests/lua/game_ui_capture.lua`, `game-ui` delta spec.

- [ ] Hovering/clicking a RmlUi button (`#start`, `#continue`) reports `GameUI.WantCaptureMouse() == true` and does not also trigger a viewport pick or gameplay click; hovering a `pointer-events:none` HUD crosshair/FPS or main-menu dead zone lets gameplay input proceed.
- [ ] Clicking outside any visible RmlUi document reports unhandled so world input proceeds normally.
- [ ] While an ImGui text field or RmlUi input has keyboard focus, world hotkeys are gated; after clicking back into the viewport, keyboard state is clean (no stuck Shift/Ctrl/W).

## 7. Blockers and gaps for the A/B baseline

1. **Windows-only manual items**: the Win32 IME virtual-key guard (`#if PLATFORM_WINDOWS`) and the Windows pre-focused `CreateWindowW` bootstrap cannot be exercised on this macOS host; they remain open for native Windows validation (task 6.2).
2. **Physical gamepad / multi-monitor Retina switching**: not covered by headless `joystick_smoke` (no controller attached) or single-display automation; left as manual checklist items.
3. **Pre-existing render-baseline drift**: checked-in `feature_hdr_off`/`feature_hdr_on` PNGs fail `frac_gt_8` (0.0095-0.0115 vs 0.004) on this host due to smoke-puff and HUD-badge differences. Fresh SFML captures in `render-opengl/` and `render-opengl-rt0/` serve as the same-session A/B reference for SDL parity (task 5.3).
4. **Concurrent working-tree activity**: untracked task-1.2 files (`engine/Fury/Platform/`, `tests/native/PlatformWindowTests.cpp`) appeared during the run and `JoyInputUtil.{h,cpp}` / `InputUtil.h` were modified at 14:51 after captures completed. None are part of the pre-change binary baseline and all were left untouched.
