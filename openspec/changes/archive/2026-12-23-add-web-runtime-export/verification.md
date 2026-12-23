# Native baseline evidence

Recorded 2026-12-22 on clean master tree `6254a2a` before the shared web-runtime refactors.

## Prerequisite acceptance

- `add-window-platform-abstraction`: archived 2026-12-21, merged as `f47541e`. The archived final verification records user-interactive SDL editor acceptance on macOS, with SFML/SDL parity artifacts under `test-artifacts/window-sdl-parity/`.
- `add-webgpu-rhi`: archived 2026-12-22, merged as `6254a2a`. The archived implementation evidence records user approval of the native WebGPU view and HDR-off/on baselines, 124/124 WebGPU and 868/868 existing-backend shader compilations, and isolated pak boot without compiler invocations.
- Native Windows validation remains an explicitly open host-coverage item for both prerequisites.

The baseline binaries were `/tmp/fury-webgpu-bin/fury` and `/tmp/fury-webgpu-asan-bin/fury`, built from a tree byte-identical to `6254a2a`. WebGPU cook output was redirected to `/tmp/webrt11-ddc`; tracked `examples/DDC` content was not changed.

## Rendering baselines

Commands, run from `examples/` with `FURY_DDC=/tmp/webrt11-ddc`:

```sh
python3 ../tests/render_baseline.py --scenario feature_hdr_off --backend webgpu --binary /tmp/fury-webgpu-bin/fury
python3 ../tests/render_baseline.py --scenario feature_hdr_on --backend webgpu --binary /tmp/fury-webgpu-bin/fury
```

- HDR-on: semantic, temporal, and image checks passed with zero image diff.
- HDR-off: semantic and temporal checks passed. The first image run differed only in the HDR OFF UI badge (`frac_gt_8=0.0018`, tolerance `0.0010`); an immediate repeat passed with zero image diff.
- Browser baselines will be independent of these native images.

## Pak, streaming, physics, and input

```sh
python3 tests/run.py run --lane headless --fury /tmp/fury-webgpu-asan-bin/fury --filter physics --filter joystick --filter streaming --filter pak
python3 tests/run.py run --lane render --filter streaming_gallery_pak
```

- Passed: `physics_smoke`, `terrain_physics`, `joystick_smoke`, `console_streaming_smoke`, `streaming_disabled`, `pak_scene_load_loose`, `pak_scene_load_pak`, and `streaming_gallery_pak`.
- `streaming_gallery_pak` packaged and booted with an empty DDC and reached `GALLERY_CHECKPOINT`.
- `pak_pipeline` passed 13/14 stages across three runs, including ranged/integrity checks, corruption rejection, unpack/repack byte comparison, and pak execution. Its remaining failure moved nondeterministically between the Metal and Vulkan windowed stages: the test did not observe the `cluster_assign_shader` DDC-hit marker before its screenshot exit. This is tracked for the task 1.7 regression pass and is not a pak read/integrity failure.

Raw outputs and images are retained under `test-artifacts/webrt11/`.

## Shared native refactors

Verified 2026-12-22 in the isolated ASAN Debug build `build-webverify-asan/`:

- `thread_util_tests` passed, including zero-worker inline execution and deferred callback delivery.
- `asset_loader_tests` passed, including native workers and inline priority, bounded pump, ranged-read, and flush coverage.
- `physics_smoke` and `physics_single_threaded` both passed with rest positions `y=50.50` and reloaded `y=50.49`. The scripts assert the selected Jolt job-system mode.
- `render_scenario.lua feature_hdr_off --rhi metal --screenshot-frame 40` reached `SCENARIO_SEMANTIC_OK`, captured `/tmp/fury-webverify/feature_hdr_off.png`, and exited through the native blocking loop, `EndRun`, Lua callback teardown, and engine shutdown with no ASAN report.
- The first build caught a frame-step brace error before these successful runs; no runtime failures remain in this focused pass.

Logs are `/tmp/webverify-build2.log`, `/tmp/physics_smoke.log`, `/tmp/physics_single_threaded.log`, and `/tmp/windowed_smoke.log`.

## Native regression and web build evidence

- Task 1.7 native pass: 6/6 focused C++ tests, 15/15 selected headless tests, 4/4 streaming render checks, and 14/14 `pak_pipeline.sh` stages passed under ASAN. `Player.lua` booted from a pak through the pak-aware `require` loader. Ordinary OpenGL/Metal scenarios passed semantic and temporal checks; their image drift matched a clean-master control and is the known baseline issue. Current native WebGPU HDR-on was bit-exact; HDR-off differed only in the known top-right UI-badge antialiasing (`frac_gt_8=0.001953` vs `0.0010`, all other metrics within tolerance). Evidence is under `test-artifacts/webverify17/`, `/tmp/webverify17-*.log`, and `/tmp/webgpu-render-artifacts/`.
- Emscripten 7.0.5 and emdawnwebgpu v20261105.214757 are pinned locally under `/tmp/fury-web-emsdk`. The web target compiles and links with no `-pthread`, SharedArrayBuffer, or Atomics usage. Host import/bake/capture bodies and desktop GL are absent from the linked Wasm.
- Chromium 161.0.8219.4 loaded the real HTML shell through `tools/web/serve.py`. With no pak, the page displays `Pak: /game/game.pak was not preloaded into the deployment`, remains responsive, creates no canvas context, and schedules no game loop. Logs: `/tmp/fury-web-probe/probe4.log`; image: `/tmp/fury-web-probe/no-pak.png`.
- Web texture cooking passed: color/normal KTX2 outputs use vkFormat 37/43 with full mips, smallest-first levels, and no supercompression. An EXR cook produced vkFormat 97 RGBA16F. Native parser/payload tests passed, and a normal macOS configure plus `texture_payload_tests` rerun passed after the CMake/test-include fixes.
- A native WebGPU `furye-cli` build cooked the feature showcase with 124 WGSL targets and produced `/tmp/fury-webcook-package/game.pak`. Pak integrity, boot entry, uncompressed textures, meshes, and WGSL/reflection were verified. Subsequent packaging changes add the manifest and UI files and exclude GLSL sources; the final repackaged bundle and browser boot are verified separately below.

## Browser acceptance

An initial Chromium browser session could not reach the hardware GPU and hid `navigator.gpu`; this was not accepted as rendering evidence. Playwright WebKit 27.2 provided a real adapter for initial acceptance, and the final clean flow also passed in software-WebGPU Chromium with its own baselines.

- The async green-pixel probe passed before Lua boot. `FeatureGame.lua` loaded from the source-free pak, all required WGSL used manifest/DDC hits, RmlUi loaded its fonts/document, and the feature scene rendered with `single_threaded_services=1` and `texture_compression_bc=0`.
- Async backbuffer and four-byte buffer captures completed across frames. Reload with a pending capture, resize, keyboard Escape, and clean shutdown passed. Physical RmlUi click, pointer lock from a real mousedown gesture, and focus transient reset passed in `/tmp/fury-webkit-input/`.
- Forced device loss with a pending capture produced `WebGPU: device lost: Device was destroyed.` and clean teardown without stale completion, in `/tmp/fury-webkit-device-loss/`.
- Independent HDR baselines are checked in at `tests/baselines/webgpu-browser/hdr-0.png` and `hdr-1.png`. Repeated async captures passed pixel comparison; the latest comparison metrics were mean absolute diff `0.01038` / `0.01757` and `frac_gt_8` `0.00011` / `0.00122` for HDR-off/on, within `mean <= 1.0` and `frac <= 0.005`. Actual/expected/diff/log artifacts are retained under `/tmp/fury-webkit-hdr-*-check/`.
- The debug deployment was about 270.9 MB including a 258 MB debug Wasm and 12.2 MB pak data. Cold startup was about 31.3 s, warm startup 2.5 s, 60-frame mean 26.2 ms with a 358 ms maximum, and heap size 65,404,928 bytes. Release measurements are recorded separately when available.
- Coverage limitations: WebKit on macOS and software-WebGPU Chromium are the tested browser lanes and use separate baselines (`webgpu-browser` and `webgpu-chromium`). Other browsers, native Windows, Linux, mobile browsers, and BC-unsupported adapters remain untested.
- Release deployment: 25,127,216 bytes total (`fury.wasm` 12,690,817, `fury.js` 244,202, `fury.html` 3,348, `fury.data` 12,188,849), about 23.97 MiB. Cold startup was 29.24-29.27 s, warm startup 216-228 ms, 60-frame mean 16.18-16.30 ms with a 20 ms maximum, and heap size 72,351,744 bytes. The 2 MB stack and timed warmup account for the heap increase over the earlier debug reading. HDR-off/on baseline comparisons and all semantic, input, reload, and clean-close checks passed in Release; evidence is `/tmp/fury-release-hdr-off/` and `/tmp/fury-release-hdr-on/`.
- Sample budget guidance: use the Release profile for deployment estimates, not the roughly 258 MB debug Wasm. This feature pak is about 12.2 MB before HTTP compression; allow about 73 MB Wasm heap plus browser/GPU allocations and a 2 MB stack. Cold startup is dominated by cooked WGSL creation/asset decode on this host, while warm reload is subsecond. The 60-frame sample targets 60 Hz presentation, with loading spikes recorded separately rather than treated as steady-state frame cost.
- Safe-heap diagnostics isolated the Jolt fault to Emscripten's default 64 KB stack during inline `PhysicsSystem::Update`; the web link now uses a verified 2 MB stack. Fixed-step Jolt and the full semantic suite pass. The independent inline-loader self-test passed whole KTX2, ranged byte comparison, cancellation/stale generation, and bounded pump/flush checks.
- Negative deployments passed: corrupt pak index (`index SHA-1 mismatch`), corrupt scene payload (entry SHA plus Scene overlay), missing boot scene, missing WGSL mapping (Shader overlay with path/permutation), and null adapter. Forced device loss is covered above. This WebKit adapter supports `texture-compression-bc`, so the unsupported-BC path could not be triggered on this host; the no-adapter path covers unsupported-device diagnostics. Evidence is `/tmp/webneg/artifacts/`.
- Captures now wait for simulation time 12.5 s before taking the independent baselines, removing Debug/Release animation-phase drift. The baseline PNGs were refreshed from full passing timed captures. `tools/web/run.mjs` passes the complete suite with no skipped checks, including Jolt, loader semantics, RmlUi click, pointer lock, focus reset, reload, resize, and clean close (`/tmp/fury-webkit-final-default-2/`).
- Final cross-backend regression: focused C++ tests 7/7, headless 17/17, and WebKit Release smoke 2/2 passed. After adding the intentional manifest entry to the test's expected pak keys and source-byte comparison, `pak_pipeline.sh` passed all 14 stages in 120.1 s, including roundtrip, corruption checks, Metal, and Vulkan. Evidence is `test-artifacts/wv83/` and `test-artifacts/wv83/pak-pipeline-r2/`. OpenGL/Metal feature image comparisons retain the documented badge/campfire baseline drift, native WebGPU HDR-off retains badge-only antialias drift, and Vulkan feature HDR has no approved image baseline; these are not hidden as passes.
- Clean reproduction: fresh host and web build directories produced the pak and static deployment with only `docs/WEB_RUNTIME.md` commands. CWD Resource/Engine resolution and CWD-first cluster payload lookup replaced the earlier `CLOD_ROOT` and executable Resource symlink workarounds. The documented pak key `Projects/feature/grass.jpg` passed inline loader semantics in both browsers. WebKit and Chromium full smoke passed with no skipped checks; Chromium HDR-off/on baselines are checked in separately. Evidence is `/tmp/fury-web-clean/` and `/tmp/fury-chromium-final-off/`. Host requirements are Emscripten 7.0.5, Python 3.10+, and cached Playwright browsers.
- USER visual review completed in a real-GPU WebGPU browser: overall scene appearance was approved with no visual bugs reported. Follow-up investigation found that adopted devices skipped `Matrix4::SetDepthZeroToOne`, breaking CSM/spot depth conventions. `Engine::InitGraphics` now applies it on the adopted-device path; directional light and shadows are restored, and all four shadow-corrected WebKit/Chromium HDR lanes pass (`/tmp/fury-final-shadow-*`). Fox/James remain static in free-running `FeatureGame` because its states are disabled by default on native too; enabling them in-browser advances time and pose correctly. Tank sources are full-resolution with full mips; native pak and loose texture sharpness differ through mip/promotion behavior, and the missing sun exaggerated the softness. The user approved the shadow fix and accepted the current texture behavior without further follow-up. See `HANDOVER.md` for details.
