# add-web-runtime-export - tasks

Prerequisites: `add-window-platform-abstraction` and `add-webgpu-rhi` are implemented and accepted. Native Begin/Step/End and inline job refactors must pass native tests before Emscripten bring-up.

## 1. Native frame-step and single-threaded service preparation

- [x] 1.1 Confirm both prerequisite changes' acceptance evidence and record the native basic WebGPU HDR-off/on, pak, streaming, physics, and input baselines
- [x] 1.2 Extract `Engine::BeginRun`, `StepFrame`, and `EndRun` while preserving the native blocking loop/FPS cap, callback order, screenshots, and shutdown semantics
- [x] 1.3 Add a persistent launcher/application ownership path suitable for nonblocking `Engine.run`, and prove native Lua VM/callback lifetime is unchanged
- [x] 1.4 Make `ThreadUtil` support zero workers with inline `Enqueue`, and add tests that no thread is constructed or awaited
- [x] 1.5 Factor AssetLoader request execution from `WorkerMain`, add explicit Inline mode with bounded Pump and MEMFS/filesystem Flush, and preserve native worker behavior/mailboxes
- [x] 1.6 Add a single-threaded Jolt job-system configuration using `JobSystemSingleThreaded` and verify deterministic fixed-step physics without a thread pool
- [x] 1.7 Run native headless, AssetLoader/AssetStreaming, pak ranged-read, physics, RmlUi, and basic WebGPU/native rendering regressions for all shared refactors

## 2. Emscripten build graph and HTML shell

- [x] 2.1 Add Emscripten platform macros/CMake handling with no unconditional Threads package, no SFML, and a runtime-only `build-web` target
- [x] 2.2 Configure Emscripten SDL2, emdawnwebgpu, FreeType, Lua/sol2 exceptions, Jolt Wasm options, and other portable dependencies with no `-pthread`
- [x] 2.3 Exclude editor/CLI/cook/import/probe-bake/NFD/Kraut/Tracy/gfxrecon/process-capture/host-shader staging sources and reject explicitly enabled unsupported options clearly
- [x] 2.4 Produce the initial HTML/JS/Wasm shell with canvas, loading state, fatal error overlay, console forwarding, correct static MIME handling, and a documented local static server
- [x] 2.5 Audit linked symbols/source lists for `std::thread`, process spawning, desktop GL, and host-only file/tool assumptions; resolve all unintended runtime inclusions

## 3. Asynchronous WebGPU and browser lifecycle

- [x] 3.1 Extend `WgpuCompat` with asynchronous adapter/device requests, validated features/limits, Emscripten event processing, device-loss/uncaptured-error routing, and no native WaitAny calls
- [x] 3.2 Implement browser SDL canvas surface creation/configuration/acquire/present using drawable pixels and shared native WebGPU resource/pipeline code
- [x] 3.3 Implement `WebApplication` states for pak load, device request, Lua boot, running, closing, and failure, owning the Lua VM/callbacks until engine teardown completes
- [x] 3.4 Drive `StepFrame` through `emscripten_set_main_loop_arg`/requestAnimationFrame, with event/completion pumps, inline packets, clean close/reload, and no blocking FPS sleep
- [x] 3.5 Force browser `r.renderthread=0` and `webgpu`-only selection, log rejected overrides, and make device/probe failure display the overlay without OpenGL fallback or a game loop
- [x] 3.6 Verify SDL browser keyboard/mouse/text/wheel/focus/pointer-lock user gestures, canvas resize/devicePixelRatio, RmlUi coordinates, and focus transient resets

## 4. Web pak, Lua, and texture portability

- [x] 4.1 Add `--texture-target web` cook/manifest mappings for mip-complete uncompressed RGBA8/sRGB and RGBA16F KTX2 without whole-file supercompression
- [x] 4.2 Extend KTX2 parsing and WebGPU upload for the uncompressed vkFormats, level order/dimensions, sRGB usage, and 256-byte staging-row alignment
- [x] 4.3 Preload the host-produced pak at `/game/game.pak`, set the deliberate MEMFS CWD, mount `PakBackend`, and boot its scene with canonical paths and integrity/ranged reads unchanged
- [x] 4.4 Add a pak-aware Lua chunk/package loader and migrate included nested boot/sample scripts away from required raw `dofile`/`loadfile`; test a chunk present only in the pak
- [x] 4.5 Integrate Inline AssetLoader Pump/Flush with streaming and inline RHI jobs, enforcing per-frame budgets while preserving generations, fallback, eviction, and idle semantics
- [x] 4.6 Implement optional BC package feature declaration/validation and actionable errors; prove the baseline uncompressed package requests no BC feature
- [x] 4.7 Verify an isolated web pak with no loose asset URLs, host paths, source shaders, host DDC, or compiler libraries, including nested Lua, UI fonts/images, meshes, and ranged texture reads

## 5. Asynchronous readback and browser test bridge

- [x] 5.1 Add an RHI readback request/mailbox API with explicit ownership/completion semantics while preserving existing native synchronous wrappers
- [x] 5.2 Implement WebGPU browser map/queue callbacks and staging/request retention, delivering results in a later frame without Asyncify or main-thread spinning
- [x] 5.3 Convert browser screenshot/GPU-dump/test captures to stateful requests and make unsupported synchronous diagnostic getters report unavailable rather than deadlock
- [x] 5.4 Expose a small JS test bridge for capture request/status/completed bytes and semantic engine markers, polling from JavaScript while browser frames continue
- [x] 5.5 Test backbuffer and buffer readbacks across frame boundaries, page close during pending capture, resize, and device loss without stale writes or double completion

## 6. Browser basic deferred bring-up

- [x] 6.1 Complete an asynchronous WebGPU triangle/probe in the actual HTML shell with validation errors surfaced and no WebGL context
- [x] 6.2 Boot the cooked basic feature-showcase pak and resolve WGSL/reflection, Y orientation, shadow-border, mip, uniform-ring, and RmlUi issues using browser evidence
- [x] 6.3 Verify basic deferred HDR-off semantic content and approve the independent WebGPU-browser screenshot baseline
- [x] 6.4 Verify basic deferred HDR-on tone mapping/exposure/color conversion and approve its independent browser baseline
- [x] 6.5 Verify Lua gameplay, single-threaded Jolt, divisor instancing, transparency/particles, RmlUi interaction, resize/focus, and clean page reload
- [x] 6.6 Verify clustered-lighting/GPU-cluster/visibility requests produce diagnostics and ordinary whole-mesh deferred geometry without unsupported commands or shader artifacts

## 7. Browser automation and acceptance

- [x] 7.1 Add a pinned Playwright browser runner and static-server fixture with recorded Chromium software-WebGPU flags and no COOP/COEP headers
- [x] 7.2 Automate cold boot, semantic success markers, no loose assets/compiler/OpenGL fallback, and fatal console/WebGPU-validation failure detection
- [x] 7.3 Automate deterministic HDR-off/on captures through the async bridge, separate browser baselines, and retained actual/expected/diff/log artifacts
- [x] 7.4 Automate keyboard/mouse/RmlUi input, canvas resize/DPI, focus reset, and repeated page reload/shutdown
- [x] 7.5 Automate inline loader whole/ranged reads, cancellation/stale generations, bounded streaming/flush convergence, and Jolt semantic checks
- [x] 7.6 Automate missing pak entry, corrupt pak, unsupported device/feature, missing WGSL, and pending-capture failure paths with actionable overlay/console diagnostics
- [x] 7.7 Complete USER visual/interactive review in at least one real-GPU WebGPU browser and record any untested browser/OS/mobile coverage explicitly

## 8. Documentation and final verification

- [x] 8.1 Document host cook/package commands, Emscripten/Dawn pins, CMake options, output layout, static serving, browser requirements, basic feature support, disabled advanced paths, and ephemeral storage
- [x] 8.2 Measure and record deployment/pak sizes, Wasm memory growth, cooperative-load frame impact, cold/warm startup, and basic scene frame time; document sample budgets
- [x] 8.3 Re-run native SFML/SDL and OpenGL/Metal/Vulkan/WebGPU regression lanes after all shared changes, plus the complete browser automation lane
- [x] 8.4 Reproduce the full flow from a clean build using only documented commands, serve the resulting static directory without isolation headers, and record final evidence or remaining host-specific open items
