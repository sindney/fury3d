# add-web-runtime-export - design

## Context

With the window abstraction and native WebGPU backend in place, the remaining blockers are runtime lifecycle and build/deployment assumptions rather than Lua, RmlUi, Jolt, or pak feasibility. `Engine::Run` is a blocking loop (`engine/Fury/Engine.cpp:718-875,890-1185`) and Lua invokes it through a local `sol::state` in `examples/main.cpp`. Browser `Engine.run` must return without tearing down that VM while frames continue.

The no-pthreads inventory is bounded: render threading already has `ExecuteInline`; RHI jobs execute directly with no render thread; `ThreadUtil` can be constructed with zero workers; `AssetLoader` always constructs a worker and condition-waits (`AssetLoader.cpp:28-42,311-323`); and `PhysicsWorld` allocates `JobSystemThreadPool` (`PhysicsWorld.cpp:145-161`) although Jolt provides `JobSystemSingleThreaded`. Probe baking/tracing and native capture/cook tools create threads or processes and remain host-only.

Pak loading uses seekable `std::ifstream`, verified ranged reads, and independent cursors (`PakFile.cpp:286-650`), so a pak preloaded into MEMFS works without an HTTP VFS. Canonical keys depend on the working root (`FileUtilPath.cpp`), so the virtual CWD/layout is deliberate. Raw Lua `dofile` bypasses `AssetBackend` and must not be required for pak-resident boot scripts.

This change depends on `add-window-platform-abstraction` and `add-webgpu-rhi`, including their basic-renderer limitations and cooked WGSL/reflection.

## Goals / Non-Goals

**Goals:**

- Static-hosted Emscripten `fury` using SDL2 canvas/input and `emdawnwebgpu`, with no WebGL context.
- Async device bootstrap, requestAnimationFrame frame stepping, persistent launcher/Lua lifetime, and useful HTML diagnostics.
- No pthreads/SharedArrayBuffer/isolation headers: inline rendering, cooperative asset jobs, zero generic workers, and single-threaded Jolt.
- Existing pak format in MEMFS, pak-aware Lua loading, uncompressed portable KTX2 baseline, and no browser compiler/host tools.
- Async browser readbacks and automated real-browser basic deferred HDR-off/on acceptance.

**Non-Goals:**

- Browser editor/CLI/import/cook/probe bake, native dialogs, Tracy sockets, native process/capture relaunching, or audio/network replacements.
- Compute/SSBO lighting, GPU cluster/indirect/visibility paths, mobile certification, persistent saves, HTTP on-demand pak streaming, pthreads, or Asyncify as the baseline architecture.

## Decisions

### D1. Use a dedicated no-pthreads Emscripten build graph

Add web platform macros and a `build-web` configuration that accepts Emscripten instead of rejecting it as an unknown OS. Build only the runtime; do not produce `furye`, `furye-cli`, native importer/cook/capture tools, NFD, Kraut, gfxrecon, Tracy, or host Slang/Tint staging.

- Window: Emscripten SDL2 port (`USE_SDL=2`) through the existing SDL adapter.
- GPU: `--use-port=emdawnwebgpu`; no OpenGL loader/context sources.
- UI: RmlUi with Emscripten's FreeType port instead of the native SFML-provided FreeType arrangement.
- Runtime dependencies: Lua/sol2, Jolt Wasm options, meshoptimizer, tinygltf, LZ4/SHA1/STB; enable the C++ exception support required by engine/sol2.
- Threads: no `-pthread` and no unconditional `find_package(Threads REQUIRED)` for this target.

Explicitly enabled unsupported native-only options fail configure with a useful message. Native build graphs remain unchanged.

### D2. A WebApplication owns asynchronous bootstrap and Lua lifetime

Add a web entry/application object with states `LoadingPak -> RequestingDevice -> BootingLua -> Running -> Closing/Failed`:

1. Emscripten preloads `game.pak` into `/game/game.pak`; set `/game` as CWD and mount it through `PakBackend`.
2. Construct the SDL platform/core engine without GL. Request WebGPU adapter/device through the shared compatibility layer. Baseline required features/limits come from the WebGPU policy; an optional BC package supplies its feature requirement at build time.
3. On device success, adopt the device, create/configure the canvas surface, and evaluate the Lua boot script. Because browser RHI is always WebGPU, device request does not need to wait for a scene's native RHI preference.
4. Lua `Engine.run` calls `BeginRun`, schedules the frame callback, and returns. `WebApplication` retains `sol::state`, Lua callbacks, engine, and pak session until close; returning from the boot chunk does not destroy them.
5. Adapter/device, pak, Lua, or probe failure enters `Failed`, displays the HTML overlay, and never schedules the game loop.

This avoids Asyncify during startup and avoids evaluating a script twice. Native launcher flow remains blocking and unchanged.

### D3. Extract BeginRun/StepFrame/EndRun from the native loop

Refactor `Engine::Run` into setup, one-frame, and teardown operations. Native `Run` wraps them in its existing loop and FPS cap. Browser passes `StepFrame` to `emscripten_set_main_loop_arg`, which uses requestAnimationFrame:

- Pump SDL events and asynchronous completions.
- Run fixed/update work and Lua callbacks.
- Build and execute one packet inline, present, and deliver frame/readback mailboxes.
- On close, cancel the main loop, run `EndRun`, then let `WebApplication` destroy Lua and platform objects in callback-safe order.

Browser FPS throttling uses requestAnimationFrame, not a blocking sleep. Timing uses the existing chrono clock. The refactor is validated natively before connecting Emscripten so shared-loop regressions are not blamed on the browser.

### D4. All runtime job systems have explicit single-threaded modes

- Force `r.renderthread=0` after logging any requested override. `FrameExecutor` and RHI jobs already execute inline.
- Construct `ThreadUtil` with zero workers and make public `Enqueue` execute inline when no workers exist.
- Add `AssetLoader::Mode::Inline` as explicit state. Factor one request's read/ranged-read/decompression into `ExecuteJob`; the native worker and browser pump call the same function. Browser `Pump` executes a bounded count/byte allowance and posts to the existing completion mailbox. `Flush` drains accepted MEMFS-local jobs and inline RHI uploads without condition-variable waits.
- Use `JPH::JobSystemSingleThreaded` with a bounded job count. No hardware-concurrency thread pool is constructed.
- Exclude browser probe-bake/tracer thread entry points and native process/thread tools. Probe assets, if consumed later, are baked on the host; they are not required for basic acceptance.

Streaming keeps generations, priorities, bounded queues, fallback resources, and idle semantics. Only execution location changes.

### D5. MEMFS and the existing pak backend are the entire asset transport

Preload one pak at a fixed path and preserve the root used to generate canonical keys. Mount/read its boot entry through `PakBackend`; all texture/mesh/UI/script reads continue through `AssetBackend`, including verified ranged reads and LZ4 blocks. No HTTP range/VFS implementation is added.

Install a pak-aware Lua chunk loader or convert included launcher/sample nested loads to `FileUtil.LoadString` + `load`. Raw `dofile`/`loadfile` is allowed only for intentional loose MEMFS files, never for a script that exists only in the pak. Lua `io`/`os` operate on MEMFS; writes are ephemeral and are not presented as persistent saves.

### D6. Browser WebGPU is a compatibility mode of the native backend

`WgpuCompat` gains async adapter/device callbacks and Emscripten event processing. The SDL adapter identifies the canvas (normally `#canvas`); WebGPU creates/configures the surface from drawable pixels, acquires per-frame textures, and performs browser presentation semantics. Native `WaitAny` calls are excluded from Emscripten.

Device/uncaptured errors and device loss reach both the engine log and HTML overlay. Resize reconfigures from the SDL drawable snapshot. The same WGSL, reflection, PSO keys, offscreen Y variants, bind groups, arenas, and basic capabilities are used on native and browser.

### D7. Browser readbacks are asynchronous requests, not yielding spins

Add an RHI readback request/mailbox path that owns staging buffers and callback state until map/queue completion. Native backends can retain their synchronous wrappers. Browser screenshot/GPU-dump/test consumers become stateful requests completed in a later frame; unsupported synchronous diagnostic getters report unavailable rather than spinning.

A small JS test bridge can request a backbuffer readback and expose completed bytes/status to the test runner. The runner polls from JavaScript while the browser continues scheduling frames. No Asyncify, main-thread busy wait, or per-frame readback is required.

### D8. Web textures use a portable uncompressed KTX2 profile

`--texture-target web` cooks color/normal sources to mip-complete uncompressed RGBA8 KTX2 (sRGB where usage requires) and HDR to RGBA16F, without whole-file supercompression. Extend `Ktx2Loader` beyond its BC-only vkFormat set and upload levels with WebGPU's 256-byte staging row alignment. Existing BC targets remain unchanged.

The baseline works without `texture-compression-bc`. A BC package is a separate explicit choice whose feature requirement is checked at adapter/device creation and reported with the texture/profile on failure. Download size is addressed by HTTP gzip/Brotli and later profiles, not by silently substituting unsupported compressed textures.

### D9. The HTML shell and static server are part of the product

The shell owns a canvas, loading/progress text, fatal error overlay, and browser-console forwarding. Emscripten outputs HTML/JS/Wasm/data into one directory. The documented static server supplies correct Wasm MIME and ordinary static byte serving; no COOP/COEP or application server is needed. HTTP compression is orthogonal to pak hashes.

Native file dialogs, settings persistence, GPU-capture relaunch, and shell-based cook code are not linked. Browser console/runtime diagnostics identify pak paths, shader permutations, and failing startup phase.

### D10. Browser tests use real browser scheduling and independent baselines

Add a pinned Playwright-based harness and small static server. It loads the actual deployment, waits for semantic Lua/engine success markers, and captures through the async readback bridge. It checks:

- Core WebGPU boot with no isolation headers and no loose assets/host DDC.
- Basic feature-showcase HDR-off/on semantics and browser-specific image baselines.
- RmlUi rendering/input, keyboard/mouse, canvas resize/DPI, and focus reset.
- Inline loader ranged reads, promotion/flush convergence, Jolt stepping, and clean page reload/shutdown.
- Unsupported advanced settings retain ordinary deferred geometry.
- No uncaught JavaScript exception, fatal console message, Dawn validation error, or hidden OpenGL fallback.

Chromium software-WebGPU flags are recorded in the harness; native Dawn success is never accepted as browser evidence. Browser logs and actual/expected/diff images are retained on failure.

## Risks / Trade-offs

- [Lua VM is destroyed when nonblocking Engine.run returns] -> WebApplication owns it through Closing and native Begin/Step/End behavior is tested first.
- [A synchronous wait deadlocks browser callbacks] -> Inline MEMFS flush only for CPU jobs, async GPU request/mailbox path, and unsupported sync diagnostics; no busy waits or baseline Asyncify.
- [An overlooked std::thread/process dependency breaks Wasm] -> No-pthreads source audit, explicit job modes, native-only source exclusions, and clean Emscripten configure/link gate.
- [SDL canvas assumptions differ across Emscripten versions] -> Pin Emscripten, isolate canvas selector/surface creation, and test native SDL separately from browser SDL.
- [Raw Lua file loads bypass the pak] -> Pak-aware chunk loader and a pak-only nested-script acceptance test.
- [Uncompressed pak/download memory is large] -> ALLOW_MEMORY_GROWTH with documented budgets, HTTP compression, bounded streaming, and optional validated BC profiles later.
- [Browser and native WebGPU behavior diverges] -> Share backend/shader code, use browser-specific baselines, and treat validation/console errors as failures.
- [Single-threaded loading causes frame stalls] -> Bounded cooperative pump, base-resource fallbacks, explicit flush only for tests/immediate consumers, and frame-time evidence.
- [Ephemeral MEMFS is mistaken for persistent settings] -> Document it and keep persistent browser saves out of scope.

## Migration Plan

First extract native Begin/Step/End and inline loader/job modes and verify them natively. Then add the minimal Emscripten build and async triangle/basic scene, followed by MEMFS pak/Lua, browser readbacks, and full HDR/RmlUi/input acceptance. Native builds and packages remain usable throughout. A web failure does not require reverting native WebGPU or SDL changes; the web target can remain disabled while native fixes land independently.

## Open Questions

- Exact Emscripten SDK and emdawnwebgpu revision pair; pin them in the web build documentation/CI after the first configure/device probe.
- Chromium software-WebGPU flag set available on the acceptance host; encapsulate it in the browser runner and retain a manual real-GPU browser checklist.
- Initial Wasm memory growth ceiling and pak-size budget for the selected sample; measure during acceptance rather than guessing a universal game budget.
