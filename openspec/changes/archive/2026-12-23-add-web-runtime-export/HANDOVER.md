# add-web-runtime-export handover

## Current state

- All 47 OpenSpec tasks are checked complete, including the user's real-GPU browser review. The user approved the overall scene appearance with no visual bugs reported, then asked three follow-up questions: directional light/shadows, fox/James animation, and tank texture sharpness. The shadow defect was fixed and re-verified; animation behavior is explained below; texture evidence is recorded for any optional future streaming work.
- The user reviewed and approved the shadow fix and chose to leave tank texture tuning as optional follow-up work.
- `verification.md` contains the acceptance evidence. `tasks.md` has the final checklist. This file is the continuation brief.
- The implementation and acceptance records are archived with the change. `tools/branding/` is unrelated user/other-session work and is not included. `node_modules` is ignored.

## What was implemented

- Native `Engine::BeginRun`, `StepFrame`, `EndRun` extraction with the native blocking loop preserved. `RuntimeApplication` owns Lua lifetime for nonblocking browser startup.
- Zero-worker `ThreadUtil`, explicit inline `AssetLoader` with bounded Pump/Flush, and single-threaded Jolt using `JobSystemSingleThreaded`.
- Dedicated `engine/Web.cmake` Emscripten runtime graph: SDL2, emdawnwebgpu, FreeType, Lua/sol2, Jolt, RmlUi, no editor/CLI/import/bake/capture tools, no pthreads, no OpenGL/WebGL.
- `examples/WebApplication.*`: pak mount, async device request/probe, Lua boot, rAF frame loop, close/failure handling, JS capture and semantic-test exports.
- Browser WebGPU: async adapter/device, canvas surface, offscreen presentation target plus fullscreen blit when surface `CopySrc` is unavailable, async readback mailbox, device-loss routing.
- Web pak profile: uncompressed RGBA8/sRGB and RGBA16F KTX2, manifest-driven cooked WGSL lookup by shader path/permutation, no GLSL sources or host compilers in the pak.
- Pak-aware Lua `require`/`loadfile`, UI resource packaging, async browser capture bridge, Jolt/loader/UI semantic self-tests, Playwright runner and static server.
- Independent WebKit and Chromium HDR-off/on baselines and a clean-build reproduction guide in `docs/WEB_RUNTIME.md`.

## Verification summary

- Focused native C++ tests: 7/7. Selected headless tests: 17/17. `pak_pipeline.sh`: 14/14 stages after updating the expected pak key set for `game.cookmanifest.json`. Evidence: `test-artifacts/wv83/` and `test-artifacts/wv83/pak-pipeline-r2/`.
- Native WebGPU HDR-on is bit-exact. HDR-off has only known UI-badge antialiasing drift. OpenGL/Metal retain documented badge/campfire baseline drift. Vulkan feature HDR has no approved image baseline; do not claim that image comparison passed.
- Full WebKit and Chromium smoke passes: async probe, source-free pak/WGSL, Jolt and inline loader semantics, async texture and four-byte buffer readbacks, physical RmlUi click, pointer lock, focus reset, resize, reload with pending capture, and clean close.
- Negative paths pass: missing pak, corrupt index, corrupt payload, missing scene, missing WGSL mapping, null adapter, and forced device loss with pending capture. This WebKit adapter supports BC, so unsupported-BC could not be tested.
- Clean reproduction from fresh build dirs passes in both browsers with no skipped checks. Evidence: `/tmp/fury-web-clean/` and `/tmp/fury-chromium-final-off/`.
- Release deployment: 25,127,216 bytes (~23.97 MiB), cold ~29.25 s, warm ~0.22 s, mean frame ~16.2 ms, heap 72,351,744 bytes. Software Chromium is much slower (about 104 ms/frame in the clean run); do not use it for performance acceptance.

## Open visual follow-ups for the next agent

### 1. Directional light and shadows: RESOLVED

Root cause and fix:

- Async browser device adoption happened before `Engine::InitGraphics`; its early return skipped `Matrix4::SetDepthZeroToOne`, leaving CSM/spot projections in GL `[-1,1]` depth while WebGPU clips `[0,1]`.
- `engine/Fury/Engine.cpp` now applies the active device's depth convention on the adopted-device path too, and resolves browser RHI selection there. Directional light and shadows are restored.
- Shadow-corrected WebKit and Chromium HDR-off/on full suites all pass. Images: `/tmp/fury-final-shadow-off/`, `/tmp/fury-final-shadow-on/`, `/tmp/fury-final-chromium-shadow-off/`, `/tmp/fury-final-chromium-shadow-on/`.
- A/B evidence before the fix: `r.csm 0` restored sunlight; `r.csm 1` made nearly everything shadowed. This matched the projection-depth mismatch, not a missing light component or shader.

Useful artifacts if another depth issue appears:

- `/tmp/fury-vis-invest/browser/probe_semantic.json`, `probe_csm_off.png`, `probe_sun_noshadow.png`, and `clean_browser.log`.
- `engine/Fury/Pipeline.cpp` (`GetCropMatrix`, `ShadowOffsetMatrix`) and `engine/Fury/Matrix4.cpp` remain the relevant math.

### 2. Fox and James animation: EXPECTED FeatureGame behavior

- `FeatureGame.lua` never enables its animator states. Deserialization creates disabled states at time zero on both native and browser, so free-running showcase characters stay at the bind/first pose.
- `tests/lua/render_scenario.lua` explicitly enables states and pins time 0.8. That is why the native baseline shows an active pose; it is not a free-running animation comparison.
- Browser proof: after `SetEnabled(true)` and speed 1.0, fox and James state times advance and the rendered pose changes. Engine time and skinning work.
- If animated showcase behavior is desired, enable the states in `FeatureGame.lua` or the scene bootstrap; this is a gameplay choice, not a web runtime defect.

### 3. Tank texture sharpness: EVIDENCE, NOT A SIMPLE SOURCE DOWNSCALE

- The web profile emits full-mip uncompressed KTX2 and the sources are 1K-class textures. Blurry tanks are not automatically explained by source resolution.
- Native pak textures can remain at a lower resident mip. `body.jpg` and `wheels.jpg` were observed at 64x64 while desired levels were finer, even on native. Loose JPEGs use full resolution. This accounts for real pak-versus-loose sharpness differences.
- Browser textures queried by the visual probe were `IsStreamed()==false` with full mip chains, and the streaming manager issued zero requests. Do not assume the browser is running the same promotion state as native pak streaming.
- The missing sun made camo look especially muddy. With `r.csm 0`, browser tank gradient sharpness was close to native pak; with shadows fixed, compare against native pak rather than native loose before doing more work.
- If further investigation is wanted, verify the actual bound RHI mip count and compare `Streaming.GetTextureResidency` with native pak state. `AssetStreamingRuntime.cpp`, `AssetStreamingManager.cpp`, `StreamedRHIUploadService.cpp`, and `DeferredPipeline.cpp` coverage/desired-level logic are the relevant files.
- Artifacts: `/tmp/fury-vis-invest/tank_4way.png`, `native/pak_fix_f120.png`, `native/fg_direct_rt0_f30.png`, `browser/probe_csm_off.png`, and `browser/probe_semantic.json`.

## Important traps and fixes already applied

- Jolt exceeds Emscripten's default 64 KB stack. `engine/Web.cmake` uses `-sSTACK_SIZE=2097152`; safe-heap verification passed. Do not lower it without re-running physics.
- Async/adopted devices must apply `Matrix4::SetDepthZeroToOne` from capabilities. Skipping it breaks CSM/spot depth projection and receiver comparison. This is fixed in `Engine::InitGraphics` and verified in all four browser HDR lanes.
- Browser surfaces may reject `wgpuSurfacePresent`; presentation is rAF-driven. If surface `CopySrc` is absent, the engine renders to `LastPresented` and blits to the canvas. Do not restore the direct copy-only path.
- SDL reports `NativeWindowType::None` on Emscripten; surface creation must still use selector `#canvas`.
- Async readbacks require staging retention and callbacks, no `WaitAny`, no Asyncify, no spinning. `HEAPU8`, `_malloc`, and `_free` are exported for the JS bridge.
- Cooked WGSL lookup requires `game.cookmanifest.json` plus exact shader path/permutation matching. `game.cookmanifest.json` is intentionally included in every pak; `tests/pak_pipeline.sh` was updated accordingly.
- Canonical feature texture key is `Projects/feature/grass.jpg`, not bare `grass.jpg`. The loader self-test uses the canonical path.
- `CookPipeline::ResolveCookAsset` checks CWD `Resource/` and `Engine/` before executable fallback. `ClusterLodPayloadStore` prefers CWD `Resource/ClusterLOD`. These avoid `CLOD_ROOT` and Resource symlinks in the clean flow.
- Web `Gui::Initialize` must run even though full ImGui is disabled; otherwise `Window.Close` cannot reach SDL.
- Browser input tests hold Escape down for two rAF frames and exit pointer lock before closing; single `press()` can miss the level poll on fast Release frames.
- Captures wait for simulation time 12.5 s, not a frame count, to avoid Debug/Release animation-phase drift.
- `RmlUi` test button uses explicit layout in `examples/Resource/Ui/WebInput.rml`; the original fixture had no reliable hit position.
- `DrawDebug` returns early when no debug content exists. Some startup-only `DebugShader`/`EditorGridShader` diagnostics were reported after that change; no per-frame spam remains. If investigating, start there but do not confuse it with the CSM issue.
- RapidJSON is pinned to upstream commit `862c39be371278a45a88d4d1d75164be57bb7e2d`, which disables the invalid const assignment operator for Emscripten Clang 24 without a local submodule patch.
- `FURY_WEB_SAFE_HEAP=ON` is available for diagnostics. Native macOS configure uses `if(APPLE AND NOT EMSCRIPTEN)` so OBJC stays enabled while the web graph does not enable it.

## Build and run commands

SDK activation on this host:

```sh
source /tmp/fury-web-emsdk/scripts/activate.sh
```

Current canonical pak: `/tmp/fury-web-clean/game.pak`.

Host tool (already built in `build-clean-host`):

```sh
cmake -S engine -B build-clean-host -DCMAKE_BUILD_TYPE=Release \
  -DFURY_WITH_TINT=ON \
  -DFURY_RUNTIME_OUTPUT_DIR="$(pwd)/build-clean-host/bin"
cmake --build build-clean-host --target furye-cli
```

Package from `examples/`:

```sh
../build-clean-host/bin/furye-cli package Projects/feature/feature.bin \
  --rhi webgpu --texture-target web \
  --ddc /tmp/fury-web-clean/ddc \
  --manifest /tmp/fury-web-clean/game.cookmanifest.json \
  --output /tmp/fury-web-clean/game.pak
```

Web build:

```sh
emcmake cmake -S engine -B build-web -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug -DFURY_WEB_PAK=/tmp/fury-web-clean/game.pak
cmake --build build-web --target fury
```

Release build:

```sh
emcmake cmake -S engine -B build-web-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DFURY_WEB_PAK=/tmp/fury-web-clean/game.pak
cmake --build build-web-release --target fury
```

Serve and test:

```sh
python3 tools/web/serve.py build-web/web --port 8765
FURY_BROWSER=webkit node tools/web/run.mjs build-web/web /tmp/fury-webkit-next
FURY_HDR=0 node tools/web/run.mjs build-web-release/web /tmp/fury-chromium-next
```

The existing server is still running at `http://127.0.0.1:8765/fury.html`.

## Coverage limits and remaining non-passes

- Other browsers, native Windows, Linux, mobile browsers, and BC-unsupported adapters are untested.
- Vulkan feature HDR has no approved image baseline. OpenGL/Metal and native WebGPU HDR-off retain documented badge/particle antialiasing drift.
- `pak_pipeline.sh` was updated for the intentional manifest entry; do not remove that entry to satisfy older tests.
- `/tmp/fury-web-emsdk` is host-local and Python 3.10+ is required. The system Python is too old for Emscripten 7.x; the activation script handles it.
