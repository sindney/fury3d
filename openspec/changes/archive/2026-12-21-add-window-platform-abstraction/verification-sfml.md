# add-window-platform-abstraction - SFML verification (tasks 2.5 and 3.7)

Recorded 2026-12-21 on macOS against the working tree implementing groups 1-3.
No production code was edited and `tasks.md` was not modified.

## 1. Provenance, build, and runtime staging

- Repository: `/Users/sindney/Documents/git/furyengine/fury3d`
- Branch / base commit: `master` @ `5e29258` plus uncommitted group 1-3 window-platform edits.
- Host: macOS 26.6.2 (Build 25G83, Darwin 25.6.0), arm64, Apple M4 Pro, Aqua GUI session available.
- Build tree: `build-window/` (`Unix Makefiles`, `FURY_RUNTIME_OUTPUT_DIR=/tmp/fury-window-bin`, `FURY_RHI_METAL=ON`, `FURY_RHI_VULKAN=ON`, `FURY_WINDOW_BACKEND_SDL=OFF`, `FURY_WITH_ASAN=OFF`, `FURY_SHIPPING=OFF`).
- Build log: `test-artifacts/window-sfml-migration/build.log`.

Build command:

```bash
cmake --build build-window --target fury furye furye-cli platform_window_tests -j 14
```

`build-window` had only been partially built, so the remaining CPU CTest executables were also built into `build-window` (no `examples/` output touched):

```bash
python3 -I -c "import re; print(' '.join(re.findall(r'add_executable\((\w+_tests)', open('engine/CMakeLists.txt').read())))" > /tmp/fury-window-test-targets.txt
xargs cmake --build build-window -j 14 --target < /tmp/fury-window-test-targets.txt
```

### Runtime resource staging (`/tmp/fury-window-bin`)

CMake stages tools next to the binaries but not `Resource/`. Both `ClusterLodPayloadStore::SourceRoot` (`engine/Fury/ClusterLodPayloadStore.cpp:48-54`) and `ResolveCookAsset` (`engine/Fury/CookPipeline.cpp:542-546`) resolve `Resource/...` relative to the executable directory when using the default DDC or cooking outside `examples/`. Without staging, headless scene loads fail with `missing mandatory cluster payload CLOD_...` and `pak_pipeline` cook fails on `/tmp/fury-window-bin/Resource/Pipeline/DeferredLightingLambert.json`.

Following the existing `/tmp/fury-asan-bin` convention, symlinks were created inside `/tmp/fury-window-bin`:

```bash
ln -sfn "$PWD/examples/Resource" /tmp/fury-window-bin/Resource
ln -sfn "$PWD/examples/Projects" /tmp/fury-window-bin/Projects
ln -sfn "$PWD/examples/Cache" /tmp/fury-window-bin/Cache
```

### Manifest binary-path note

`tests/manifest.json` hardcodes `{examples}/fury` inside render `command` arrays, and `tests/run.py` resolves `{examples}` to the repo `examples/` directory regardless of `--fury`. To exercise the fresh build without touching `examples/fury`, render runs used an untracked copy `test-artifacts/window-sfml-migration/manifest-window-bin.json` with `{examples}/fury` replaced by `/tmp/fury-window-bin/fury`. Headless runs pass `--fury` / `--furye-cli` directly (and export `FURY_BIN` / `FURY_CLI_BIN` to shell tests).

### Preservation of `examples/fury*`

`examples/fury*` were never overwritten; SHA-256 checksums before and after all runs are identical (`test-artifacts/window-sfml-migration/examples-binaries-{before,after}.sha256`):

| Binary | SHA-256 |
| --- | --- |
| `examples/fury` | `9db5bd6c7247f02d70fa3ff7e4d8f7651943621d0875047906d7bdc0ed2691dd` |
| `examples/furye` | `61a031f2699a42442eb44a604290588b35191ef696b758ad5e4fd5ca28d3f16e` |
| `examples/furye-cli` | `8993de592586cf72c9100efa65977d701b8411327a0537b5416439300a61ce7e` |
| `examples/furye-ui-tests` | `eac6e29a1ab14b4ba92bab5c8dcdfc9e7bb2646d9584e617073f70eae7169842` |

## 2. Results summary

| Gate | Result | Details |
| --- | --- | --- |
| 1. Native headless lane (`tests/run.py`) | PASS (43 pass, 1 expected skip; see section 11 re-run) | Initial run: 42 pass, 1 fail (`pak_pipeline` stage j, B1), 1 expected skip. After B1 fix: 43 pass, 0 fail, 1 expected skip (`headless-final/`) |
| 2. `platform_window_tests` + full CTest | PASS | `platform_window_tests` exit 0; CTest 35/35 (33 pass, 2 expected MoltenVK exit-77 skips) |
| 3. SFML/OpenGL feature HDR-off/on (rt=1 and rt=0) | PASS with known baseline drift | Semantics and temporal gates pass; `frac_gt_8` fails only on the documented pre-existing smoke/HUD-badge drift |
| 4. Metal / Vulkan startup/render/shutdown (rt=1 and rt=0) | PASS after B1 fix (see section 11) | No GL context created in logs; initial run segfaulted on frame 1 via `GLUnbindGeometry()`. After fix: all 4 runs exit 0 with valid frame-40 PNGs |
| 5. Vulkan / Metal visibility + indirect smokes | PASS | Vulkan visibility + Metal visibility/indirect/split pass; both Vulkan indirect smokes skip with exit 77 on MoltenVK |
| 6. OpenGL `render-thread-smoke` | PASS | 120 frames presented from the render thread, exit 0 |
| 7. Forced non-GL fallback (`--rhi=metal`, rt=0 and rt=1) | PASS | Ordered fallback log, exit 0, frame-40 PNG pixel-identical to normal OpenGL rt=0 |

## 3. Gate 1: native headless lane

Command (from repo root, fresh artifact directory):

```bash
python3 -I tests/run.py run --lane headless \
  --fury /tmp/fury-window-bin/fury \
  --furye /tmp/fury-window-bin/furye \
  --furye-cli /tmp/fury-window-bin/furye-cli \
  --artifacts /Users/sindney/Documents/git/furyengine/fury3d/test-artifacts/window-sfml-migration/headless
```

Result: exit 1; **42 pass, 1 fail, 1 skipped** (sum of durations 209.7 s).

- Expected skip: `ui_saved_scene_verify` (`missing precondition: .../headless/editor-ui/saved_scene.json`), produced only by the UI lane.
- Input/UI tests all pass: `joystick_smoke`, `game_ui`, `game_ui_smoke`, `game_ui_capture`, `game_ui_demo`, `game_ui_settings_persist`, `game_ui_slider_param`, `game_ui_spawn`, `game_ui_swim`, `game_ui_window`.
- Scene/cluster/serialization tests pass: `scene_sample_scenes_feature`, `scene_sample_scenes_island`, `scene_archive_roundtrip_feature`, `scene_archive_roundtrip_island`, `gen_lod`, `kraut_import_roundtrip`, `pak_scene_load_pak`, `streaming_disabled`, `probe_sponza_semantic`, `check_engine_ascii`.
- Sole failure: `pak_pipeline` (48.1 s) passes cook/package stages a-i and then fails at `pak_pipeline FAIL: stage j: packaged Metal scene failed`. Stage j launches the packaged scene windowed with `--rhi=metal`, which crashes on frame 1 with the same null GL function-pointer call as Gate 4 (blocker B1).

Artifacts:
- `test-artifacts/window-sfml-migration/headless/summary.json`
- `test-artifacts/window-sfml-migration/headless/logs/<test-id>.log`
- `test-artifacts/window-sfml-migration/headless-runner.log`

## 4. Gate 2: native unit tests and full CTest

Commands:

```bash
./build-window/platform_window_tests
ctest --test-dir build-window --output-on-failure
```

Results:
- `platform_window_tests`: exit 0 (`test-artifacts/window-sfml-migration/platform_window_tests.log`).
- Full CTest: exit 0; **100% tests passed, 0 failed out of 35** (18.72 s). 33 executed pass, including all OpenGL/Vulkan/Metal SH9 and probe-volume smokes, `vulkan_visibility_smoke`, `metal_visibility_smoke`, and `metal_indirect{,_split}_smoke`. `vulkan_indirect_smoke` (#30) and `vulkan_indirect_split_smoke` (#31) skip with exit 77 as expected on MoltenVK (`test-artifacts/window-sfml-migration/ctest.log`).

## 5. Gate 3: SFML/OpenGL feature HDR-off/on captures

### Render thread on (default, via `tests/run.py`)

```bash
python3 -I tests/run.py \
  --manifest test-artifacts/window-sfml-migration/manifest-window-bin.json \
  run --filter render_feature_hdr_off_opengl --filter render_feature_hdr_on_opengl \
  --fury /tmp/fury-window-bin/fury --furye /tmp/fury-window-bin/furye --furye-cli /tmp/fury-window-bin/furye-cli \
  --artifacts /Users/sindney/Documents/git/furyengine/fury3d/test-artifacts/window-sfml-migration/render-opengl
```

Context negotiation: SFML requests 4.6, negotiates `GL context 4.1` core, selects `RHI backend: opengl`.

### Render thread off (direct frame-40 captures)

```bash
(cd examples && FURY_SCENARIO=feature_hdr_off FURY_RESOLUTION=1280x720 \
  /tmp/fury-window-bin/fury ../tests/lua/render_scenario.lua feature_hdr_off \
  --rhi=opengl --render-thread=0 \
  --screenshot ../test-artifacts/window-sfml-migration/render-opengl-rt0/feature_hdr_off.actual.png \
  --screenshot-frame 40)
# repeat with FURY_SCENARIO=feature_hdr_on and feature_hdr_on
```

### Metrics vs checked-in baselines and pre-change `baseline.md`

| Capture | rt | mean_abs_diff | max_abs_diff | frac_gt_8 | Diff vs pre-change `baseline.md` rt | Diff vs rt=1 actual | Semantic / temporal |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `feature_hdr_off` | 1 | 0.2540 | 57 | 0.011383 | mean 0.2354, max 57, frac 0.009546 | n/a | PASS (fox 4.0756, james 1.9324, campfire 1.7021; tanks/title 0.0000) |
| `feature_hdr_on` | 1 | 0.3155 | 84 | 0.010879 | identical | n/a | PASS (fox 4.2555, james 2.4079, campfire 2.1742; tanks/title 0.0000) |
| `feature_hdr_off` | 0 | 0.2932 | 57 | 0.011500 | identical | 0.0391 / 22 / 0.001868 | `SCENARIO_SEMANTIC_OK` |
| `feature_hdr_on` | 0 | 0.3155 | 84 | 0.010879 | identical | 0.0000 / 0 / 0.000000 | `SCENARIO_SEMANTIC_OK` |

The `frac_gt_8` breach (> 0.004) is the pre-existing host drift documented in `baseline.md` (campfire smoke puff and `OUTPUT`/`HDR OFF` HUD badge). Pixel inspection confirms 0 pixels with diff > 8 outside the campfire smoke (`x 640..960, y 300..620`) and HUD badge (`x >= 1100, y < 120`) regions. Mean error, max error, all temporal region checks, and rt=0 vs rt=1 parity (within the 0.004 smoke tolerance) match the pre-change reference. An explicit `--window=sfml` frame-40 OpenGL rt=1 run also exits 0 and logs `fury: window backend sfml`.

Same-session A/B against pre-change `examples/fury` rt=1 (`test-artifacts/window-sfml-migration/ab-opengl/`):
- `feature_hdr_off`: `mean=0.0136, max=8, frac_gt_8=0.000000` (campfire particle jitter only).
- `feature_hdr_on`: `0.0000 0 0.000000` (pixel-identical).

Editor smoke (custom SFML ImGui adapter): `furye Editor.lua --rhi=opengl --window=sfml --render-thread=<1|0> --screenshot ... --screenshot-frame 10` exits 0 for both rt=1 and rt=0, with crisp ImGui panels, viewport grid, and `EditorGridShader`/`DebugShader` link success (`test-artifacts/window-sfml-migration/editor-opengl/`).

Backend selection diagnostics (`smokes/window-{unknown,sdl}.log`):
- `--window=unknown`: exit 0, `fury: Unknown window backend 'unknown'; falling back to 'sfml'`, frame-5 PNG written.
- `--window=sdl` (with `FURY_WINDOW_BACKEND_SDL=OFF`): exit 0, `fury: Window backend 'sdl' is not compiled; falling back to 'sfml'`, frame-5 PNG written.

Artifacts:
- `test-artifacts/window-sfml-migration/render-opengl/render/feature_hdr_{off,on}.{actual,expected,diff}.png`, `*.metrics.json`, `*.capture.log`, `*.series.png`, `*.series_cell{0..3}.png`
- `test-artifacts/window-sfml-migration/render-opengl-rt0/feature_hdr_{off,on}.{actual.png,capture.log}`
- `test-artifacts/window-sfml-migration/render-opengl-runner.log`

## 6. Gate 4: Metal and Vulkan startup/render/shutdown

Commands (from `examples/`, for `metal` and `vulkan`, with `--render-thread=1` and `--render-thread=0`):

```bash
FURY_SCENARIO=feature_hdr_off FURY_RESOLUTION=1280x720 \
  /tmp/fury-window-bin/fury ../tests/lua/render_scenario.lua feature_hdr_off \
  --rhi=<metal|vulkan> --render-thread=<1|0> \
  --screenshot ../test-artifacts/window-sfml-migration/non-gl-captures/<backend>-rt<N>-frame40.png \
  --screenshot-frame 40
```

Results:
- **No GL context creation on non-GL boot**: all four logs (`metal-rt{0,1}.log`, `vulkan-rt{0,1}.log`) show `RHI backend '...' selected by --rhi` and `RHI backend: ...` with zero `Requested: version`, `Created: version`, `GL context`, or `LoadGLFunctions` lines. Lazy graphics startup successfully avoids creating a dormant GL context.
- **Startup and Lua scene setup succeed**: Lua prints `SCENARIO_SEMANTIC_OK feature_hdr_off` before `Engine.run`.
- **FAIL on first rendered frame**: all four runs exit 139 (`EXC_BAD_ACCESS`, SIGSEGV) before the frame-40 screenshot is written. The log ends mid-line during the first frame's texture creation.
- **lldb root cause**: PC is `0x0`. Symbolicated backtrace:

```text
* thread #1, queue = 'com.apple.main-thread', stop reason = EXC_BAD_ACCESS (code=1, address=0x0)
  * frame #0: 0x0000000000000000
    frame #1: fury::GLUnbindGeometry() + 36
    frame #2: fury::Shader::UnBind() + 124
    frame #3: fury::DeferredPipeline::ExecutePacket(fury::FramePacket&) + 12292
    frame #4: fury::Engine::Run(...)::$_0::operator()(fury::FramePacket&) const + 144
```

`Shader::UnBind()` (`engine/Fury/Shader.cpp:789`) and `RenderUtil::EndDrawLines()` (`engine/Fury/RenderUtil.cpp:684`) call `GLUnbindGeometry()` unconditionally (`engine/Fury/RHI/OpenGL/GLInputAssembler.cpp:104` -> `glBindVertexArray(0)`). Because task 3.2 only loads GL function pointers for OpenGL, `glBindVertexArray` is null on Metal/Vulkan.
- **A/B check**: pre-change `examples/fury ../tests/lua/render_scenario.lua feature_hdr_off --rhi=metal --render-thread=0 --screenshot-frame 40` exits 0 and shuts down cleanly on the same host.

Artifacts: `test-artifacts/window-sfml-migration/non-gl-captures/{metal,vulkan}-rt{0,1}.log`, `metal-rt0-lldb.log`.

## 7. Gate 5: Vulkan / Metal visibility and indirect standalone smokes

Commands (from `examples/`, using `/tmp/fury-window-bin/fury`):

```bash
/tmp/fury-window-bin/fury vulkan-visibility-smoke
/tmp/fury-window-bin/fury metal-visibility-smoke
/tmp/fury-window-bin/fury vulkan-indirect-smoke
FURY_INDIRECT_SMOKE_CAPACITY=16385 /tmp/fury-window-bin/fury vulkan-indirect-smoke
/tmp/fury-window-bin/fury metal-indirect-smoke
FURY_INDIRECT_SMOKE_CAPACITY=16385 /tmp/fury-window-bin/fury metal-indirect-smoke
```

| Smoke | Exit | Output |
| --- | --- | --- |
| `vulkan-visibility-smoke` | 0 | `mode=compat32-two-pass compatibilityLayer=1 depth=30000000 identity=0,129,258,387 PASS` |
| `metal-visibility-smoke` | 0 | `resize=4x2 clear=8 PASS`, software/hardware cluster PASS |
| `vulkan-indirect-smoke` | 77 | Expected skip: `required indexed indirect or first-instance support is unavailable` (MoltenVK) |
| `vulkan-indirect-split-smoke` | 77 | Expected skip (same MoltenVK limitation) |
| `metal-indirect-smoke` | 0 | `mode=gpu-encoded-icb-range gpuCount=2 id3=3 id7=3 id11=0 PASS` |
| `metal-indirect-split-smoke` | 0 | `capacity=16385 chunks=2 range=0,2 ... PASS` |

Artifacts: `test-artifacts/window-sfml-migration/smokes/{vulkan,metal}-*.log`.

## 8. Gate 6: OpenGL render-thread-smoke

Command (from `examples/`):

```bash
/tmp/fury-window-bin/fury render-thread-smoke
```

Result: exit 0; `fury: GL context 4.1 (requested 4.6)`, `render-thread-smoke: OK, 120 frames presented from the render thread`.
Log: `test-artifacts/window-sfml-migration/smokes/opengl-render-thread-smoke.log`.

## 9. Gate 7: forced non-GL-to-OpenGL fallback

Commands (from `examples/`):

```bash
FURY_FORCE_NONGL_FAILURE=1 FURY_SCENARIO=feature_hdr_off FURY_RESOLUTION=1280x720 \
  /tmp/fury-window-bin/fury ../tests/lua/render_scenario.lua feature_hdr_off \
  --rhi=metal --render-thread=0 \
  --screenshot ../test-artifacts/window-sfml-migration/fallback/forced-fallback-metal-rt0-frame40.png \
  --screenshot-frame 40
# also run with --render-thread=1 -> forced-fallback-metal-rt1-frame40.png
# and with --rhi=vulkan --render-thread=0 -> forced-fallback-vulkan-rt0-frame40.png
```

Results (Metal `--render-thread=0`, Metal `--render-thread=1`, and Vulkan `--render-thread=0`):
- Exit 0, `SCENARIO_SEMANTIC_OK feature_hdr_off`, `SCENARIO_META ... backend=opengl ...`.
- Log order is exact:
  1. `RHI backend: metal`
  2. `[WARN] Forced non-GL device failure for OpenGL fallback validation`
  3. `[EROR] RHI backend 'metal' failed to initialize; falling back to 'opengl'`
  4. `[INFO] OpenGL fallback: native OpenGL window/context created`
  5. `[INFO] OpenGL fallback: GL functions reloaded`
  6. `RHI backend: opengl`
- Valid 1280x720 PNG at frame 40; `imgprobe diff` against the normal OpenGL rt=0 capture is `0.0000 0 0.000000` (pixel-identical).

Artifacts: `test-artifacts/window-sfml-migration/fallback/forced-fallback-metal-rt{0,1}.log` and `*.png`.

## 10. Initial blockers (both resolved in section 11)

1. **B1 (functional, group 3 regression, fixed): non-GL windowed rendering segfaulted on the first frame.** `Shader::UnBind()` (`engine/Fury/Shader.cpp:789`) and `RenderUtil::EndDrawLines()` (`engine/Fury/RenderUtil.cpp:684`) unconditionally called `GLUnbindGeometry()` (`glBindVertexArray(0)`), which was a null function pointer when lazy startup skipped `gl::LoadGLFunctions` for Metal/Vulkan. Broke Gate 4 (all `--rhi=metal` / `--rhi=vulkan` windowed runs, rt=0 and rt=1) and headless `pak_pipeline` stage j. Fixed by returning early from `GLUnbindGeometry()` when `!gl::HasGLContext()`.
2. **B2 (build, concurrent working-tree edit, fixed):** the 08:58-08:59 working-tree edits changed `RHIMetalDevice::SetBackbufferSize` to take `WindowSize` (`RHIMetalDevice.h:240`) before `MetalCommandList::BeginBackbuffer` (`engine/Fury/RHI/Metal/MetalCommandList.cpp:390`) was updated from the two-argument call. Fixed by passing `WindowSize` in `MetalCommandList.cpp`.

## 11. Re-verification after B1/B2 fixes (final build 09:18-09:19)

Incremental rebuild of `fury`, `furye`, `furye-cli`, and `platform_window_tests` succeeded (exit 0; log `test-artifacts/window-sfml-migration/build.log`), with no source files newer than `/tmp/fury-window-bin/fury`.

### Headless lane (fresh `headless-final/`)

```bash
python3 -I tests/run.py run --lane headless \
  --fury /tmp/fury-window-bin/fury --furye /tmp/fury-window-bin/furye --furye-cli /tmp/fury-window-bin/furye-cli \
  --artifacts /Users/sindney/Documents/git/furyengine/fury3d/test-artifacts/window-sfml-migration/headless-final
```

Result: exit 0; **43 pass, 1 skipped, 0 fail** (sum of durations 180.3 s). `pak_pipeline` passes in 49.3 s including the packaged Metal stage j. The only skip remains the expected `ui_saved_scene_verify` precondition skip (`headless-final/summary.json`, `headless-final-runner.log`).

### Full CTest and unit tests

`ctest --test-dir build-window --output-on-failure`: exit 0; **35/35 passed** (8.90 s; 33 pass + the same 2 expected MoltenVK exit-77 skips, `ctest.log`). `platform_window_tests` exits 0 (`platform_window_tests.log`).

### Metal and Vulkan windowed frame-40 captures

Re-ran all four combinations (`--rhi=metal|vulkan`, `--render-thread=1|0`) into `non-gl-captures/`:

- All four exit 0, log `SCENARIO_META ... backend=<metal|vulkan> ...`, write valid 1280x720 frame-40 PNGs, and show zero GL context creation / GL function loading lines.
- `metal-rt1` and `metal-rt0` are **pixel-identical** (`0.0000 0 0.000000`) to pre-change `examples/fury` Metal rt=1 (`metal-rt1-prechange.png`).
- `vulkan-rt1` and `vulkan-rt0` are **pixel-identical** (`0.0000 0 0.000000`) to pre-change `examples/fury --rhi=vulkan --render-thread=0` (`vulkan-rt0-prechange.png`). The Vulkan-vs-Metal pixel difference (mean 2.4970, max 192) is pre-existing MoltenVK output, unchanged from before the window-platform migration.

### OpenGL guard A/B check

Re-ran `feature_hdr_off` and `feature_hdr_on` frame-40 captures on OpenGL with `--render-thread=1` and `--render-thread=0`:

- `feature_hdr_on` rt=1 and rt=0, and `feature_hdr_off` rt=0: pixel-identical (`0.0000 0 0.000000`) to the pre-guard captures.
- `feature_hdr_off` rt=1: `mean=0.0087, max=5, frac_gt_8=0.000000` (campfire particle jitter only).

### Forced fallback and render-thread smoke

Re-ran `FURY_FORCE_NONGL_FAILURE=1 --rhi=metal --render-thread=0` frame-40 fallback (exit 0, identical ordered fallback log) and `/tmp/fury-window-bin/fury render-thread-smoke` (exit 0, 120 frames presented from the render thread). `examples/fury*` SHA-256 checksums remain identical to the pre-run values.

**Remaining blockers:** none for SFML tasks 2.5 and 3.7 on this host. Interactive OS input/focus/IME/gamepad items remain manual checklist gates (`baseline.md` section 6).
