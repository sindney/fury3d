# add-window-platform-abstraction

## Why

Window creation, events, DPI, and native handles currently leak SFML types through the engine and RHI surface code. That coupling blocks a browser runtime and makes every new windowing technology an engine-wide port; a small platform interface with a second native implementation is the prerequisite for WebGPU and Emscripten.

## What Changes

- Introduce a backend-neutral window/platform interface covering window lifetime, event pumping, keyboard/mouse/text input, focus, sizing and DPI, native surface handles, and optional OpenGL context operations.
- Move the existing SFML implementation behind that interface without changing its default selection or current runtime/editor behavior.
- Add SDL2 as a second native backend on Windows and macOS, including its ImGui platform adapter, native handles for non-GL RHI surfaces, and OpenGL context/thread handoff support. SDL2 supplies windowing and input only; RHI backends still own GPU rendering.
- Add startup selection through `--window=sfml|sdl` and `FURY_WINDOW`, with SFML remaining the native default. Compiled-out or unavailable backends fail clearly.
- Replace public `sf::Event`, `sf::WindowBase`, and SFML key types at engine/UI/RHI boundaries with backend-neutral types while preserving existing Lua input names and behavior.
- Vendor SDL2 with CMake options and tests for event translation, DPI/resize/focus handling, GL context ownership, and native rendering parity.
- Prepare for, but do not implement, WebGPU or Emscripten in this change.

## Capabilities

### New Capabilities

- `window-platform`: the backend-neutral window, event, DPI, native-handle, and OpenGL-context contract plus startup backend selection.
- `window-backend-sdl`: the native SDL2 implementation and its runtime/editor integration.

### Modified Capabilities

- `platform-input`: input handling consumes backend-neutral events while retaining existing bounds checks, focus reset, and Lua-visible key behavior.
- `game-ui`: RmlUi receives backend-neutral input events instead of SFML events.
- `rhi-backend-opengl`: OpenGL context creation, activation, and presentation use the window-platform interface.
- `rhi-backend-vulkan`: Vulkan surface creation consumes backend-neutral native window handles instead of requiring SFML helpers.
- `rhi-backend-metal`: the CAMetalLayer bridge consumes the active backend's native view instead of requiring an SFML window.

## Impact

- **Code**: entry-point window creation, `Engine`, `InputUtil`, `Gui`, `GameUI`, render-thread context handoff, and native surface bridges in the OpenGL/Vulkan/Metal RHIs.
- **APIs**: renderer-internal window and event types change; Lua key names and game-facing input behavior remain compatible.
- **Dependencies**: new pinned SDL2 submodule and upstream ImGui SDL2 platform adapter; SFML remains vendored and supported.
- **Build**: new window-backend CMake/source selection and `FURY_WINDOW_BACKEND_SDL` option. Both native backends are built in validation configurations.
- **Compatibility**: no scene, pak, shader, or saved-settings format changes. Native default remains `--window=sfml`.
- **Follow-on changes**: `add-webgpu-rhi` consumes the native surface interface; `add-web-runtime-export` supplies the Emscripten SDL2 configuration.
- **Out of scope**: SDL3, removing SFML, browser export, WebGPU, mobile platforms, and runtime switching of window backends.
