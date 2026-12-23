# add-web-runtime-export

## Why

The native window abstraction and WebGPU backend make a browser player possible, but Fury3D still needs an Emscripten boot model, browser lifecycle, and deployable asset bundle. This change turns those prerequisites into a static-hosted web export for the basic deferred runtime without requiring browser threads or porting the editor.

## What Changes

- Add an Emscripten build of `fury` using the SDL2 window backend, Emscripten's SDL2 port for canvas/input, and `emdawnwebgpu` for WebGPU. No OpenGL context is created.
- Add asynchronous adapter/device startup and a `requestAnimationFrame`-driven single-frame entry point; the native blocking run loop is not entered in the browser.
- Force render threading off and provide inline/cooperative asset-loading and single-threaded Jolt job execution so the default deployment needs no pthreads, SharedArrayBuffer, or COOP/COEP headers.
- Package the cooked scene and WGSL artifacts into the existing `.pak`, preload it into Emscripten's filesystem, and boot its scene entry without loose assets, host DDC, Slang, Tint, or native tools in the browser.
- Add a web cook profile using universally uploadable uncompressed KTX2 color/normal data and floating-point HDR data. BCn remains an optional package choice only when the target browser feature set is validated.
- Preserve basic deferred rendering with HDR off/on, Lua scripting, RmlUi, input/resize/focus, and non-compute whole-mesh fallbacks. Clustered compute lighting, GPU cluster, and visibility-buffer paths remain disabled.
- Handle browser-only GPU readbacks without deadlocking the main thread, and expose loading/device/shader failures in an HTML error overlay and browser console.
- Produce a static deployment directory containing HTML, JavaScript, Wasm, and pak data plus a local server and automated Chromium smoke/screenshot tests.
- Keep `furye`, `furye-cli`, import/cook tools, native dialogs, Tracy sockets, and native GPU-capture relaunching as host-only functionality.

## Capabilities

### New Capabilities

- `web-runtime-platform`: Emscripten SDL2 canvas/input, asynchronous WebGPU bootstrap, browser frame lifecycle, cooperative service execution, and browser error/reporting behavior.
- `web-deployment`: host cook/package inputs, Emscripten link outputs, preloaded pak boot, static hosting, and browser acceptance automation.

### Modified Capabilities

- `rhi-backend-webgpu`: the Dawn backend gains browser surface/present, asynchronous device creation, event processing, and nonblocking readback behavior while sharing native resource and pipeline code.
- `rhi-selection`: browser builds default to and accept only `webgpu`; failure is reported rather than falling back to unavailable OpenGL.
- `render-thread`: browser builds force the existing synchronous packet path and reject attempts to spawn a render thread.
- `asset-streaming`: browser builds preserve prioritized, bounded streaming semantics through inline/cooperative reads and completions instead of a dedicated worker thread.
- `pak-runtime-loading`: browser builds mount the preloaded pak from the Emscripten filesystem and execute asset reads cooperatively without changing canonical paths or integrity checks.
- `asset-cooking`: a web package profile selects portable texture encodings and WebGPU-only basic-renderer shader artifacts.

## Impact

- **Code**: web entry point/bootstrap, SDL2 Emscripten platform configuration, engine frame-step extraction, AsyncLoading and Jolt job-system variants, WebGPU async/readback paths, CMake platform gates, HTML shell, and browser tests.
- **Build**: new `build-web` Emscripten configuration using `--use-port=emdawnwebgpu` and SDL2, with editor/tools/profilers/native-only dependencies disabled.
- **Deployment**: host-side `furye-cli` produces the web pak; Emscripten produces the static web directory. Hosting requires correct Wasm MIME handling but no isolation headers.
- **Compatibility**: native backends and pak index/integrity formats remain unchanged. Browser storage is ephemeral unless a later change adds persistent saves.
- **Performance**: uncompressed baseline textures increase download size; HTTP compression and optional BCn packages are documented. GPU captures use asynchronous callbacks rather than blocking or Asyncify-based waits in the normal frame loop.
- **Out of scope**: editor in the browser, advanced GPU-driven rendering, mobile browser certification, multiplayer/networking, persistent saves, streaming HTTP pak downloads, pthreads, and SharedArrayBuffer hosting.
