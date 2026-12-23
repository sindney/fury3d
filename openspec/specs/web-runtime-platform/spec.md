# web-runtime-platform

## Purpose

Browser runtime platform integration over Emscripten: SDL2 canvas and input without OpenGL, asynchronous WebGPU adapter/device startup, requestAnimationFrame frame stepping, pthread-free cooperative services, DPI-aware sizing and input, nonblocking readbacks, HTML/console diagnostics, and Chromium acceptance coverage.

## Requirements

### Requirement: The browser runtime SHALL use SDL2 for canvas and input without an OpenGL context

Emscripten builds SHALL use the window-platform SDL2 adapter and Emscripten's SDL2 port for canvas creation, keyboard/mouse/text input, focus, resize, and close/page lifecycle notifications. The runtime SHALL create no OpenGL/WebGL context. The WebGPU backend SHALL own the canvas surface and presentation.

#### Scenario: Browser startup creates only WebGPU

- **WHEN** the exported page starts in a WebGPU-capable browser
- **THEN** SDL initializes canvas/input and the only graphics device/surface is WebGPU

### Requirement: WebGPU adapter and device startup SHALL be asynchronous

Browser startup SHALL request the adapter and device through callbacks, request only validated optional features and required limits, and delay engine graphics initialization until a device exists. Success SHALL continue into the normal Lua/pak boot path; failure SHALL stop startup and display an actionable error without entering a blocking loop.

#### Scenario: Unsupported browser fails clearly

- **WHEN** `navigator.gpu` is absent or adapter/device request fails
- **THEN** the page shows the failing step and no engine frame loop starts

#### Scenario: Async success preserves normal game boot

- **WHEN** the device callback succeeds
- **THEN** the preloaded pak's boot scene and Lua entry start with `webgpu` active

### Requirement: Browser execution SHALL use a nonblocking frame-step entry point

The engine SHALL expose a single-frame path that pumps platform events, performs fixed/update work, builds and executes one frame packet, presents, and pumps asynchronous completions. Emscripten SHALL drive it through `requestAnimationFrame` via `emscripten_set_main_loop`; the native blocking `Engine::Run` loop SHALL NOT run in the browser.

#### Scenario: Browser remains responsive during rendering

- **WHEN** the game runs for several hundred frames
- **THEN** input, resize, and browser callbacks continue to be processed and no busy-wait loop blocks the main thread

### Requirement: Browser service execution SHALL require no pthreads

The default web build SHALL execute rendering synchronously on the main thread, use inline/cooperative asset reads and completions, and use a single-threaded Jolt job system. It SHALL NOT require SharedArrayBuffer, pthreads, COOP, or COEP. Per-frame cooperative work SHALL remain bounded so a large queue cannot indefinitely block a frame.

#### Scenario: Static-host page has no isolation requirement

- **WHEN** the deployment is served without cross-origin isolation headers
- **THEN** scene loading, physics, rendering, and streaming operate without SharedArrayBuffer or thread-spawn errors

### Requirement: Browser canvas sizing and input SHALL match engine coordinates

The SDL adapter shall map CSS/logical size, canvas drawable pixels, and device pixel ratio into the common platform size/scale snapshot. Pointer coordinates, wheel deltas, Unicode text, pointer lock, and focus resets SHALL be converted into canonical engine coordinates and events. Pointer lock or fullscreen requests that need a user gesture SHALL be initiated only from such a gesture.

#### Scenario: Resize and high-DPI input remain aligned

- **WHEN** the canvas changes CSS size or device pixel ratio and the user clicks a UI control
- **THEN** the WebGPU surface resizes and the click reaches the corresponding RmlUi/engine position

### Requirement: Browser readbacks SHALL NOT deadlock the main thread

WebGPU buffer mapping and queue completion SHALL complete through browser callbacks. Browser screenshots, GPU dumps, and buffer diagnostics SHALL use a request/callback or frame-mailbox API that completes in a later browser turn; synchronous native-only diagnostic APIs SHALL report unsupported where no asynchronous consumer exists. A busy spin on the browser main thread SHALL NOT be used, and baseline web builds SHALL NOT require Asyncify. Normal rendering SHALL NOT pay a readback wait.

#### Scenario: Screenshot readback completes

- **WHEN** browser automation requests a screenshot or buffer diagnostic
- **THEN** JavaScript callbacks continue while mapping is pending and the requested bytes are returned exactly once

### Requirement: Browser errors and diagnostics SHALL be visible outside the canvas

The HTML shell SHALL expose loading state, adapter/device/shader/pak failures, and fatal Lua errors in an error overlay and browser console. Engine logs SHALL remain available to automation with scene, shader, or asset context. A successful loading screen SHALL NOT be treated as a successful render test.

#### Scenario: Missing pak entry is actionable

- **WHEN** the preloaded pak lacks a required scene asset
- **THEN** the browser console names the canonical path and the page reports load failure rather than hanging

### Requirement: Browser acceptance SHALL exercise actual runtime behavior

Automated Chromium runs SHALL verify asynchronous boot, semantic scene content, basic deferred HDR-off/on captures, RmlUi, keyboard/mouse input, resize, cooperative streaming, and clean shutdown/reload. Native Dawn results SHALL NOT substitute for browser results.

#### Scenario: Browser smoke reaches a rendered interactive scene

- **WHEN** the static deployment is loaded by the browser test runner
- **THEN** semantic success markers and a nonblank approved capture are produced and no uncaught exception, WebGPU validation error, or console fatal error occurs
