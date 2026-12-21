# add-window-platform-abstraction - design

## Context

SFML is part of public engine and RHI APIs, not just the launcher. `Engine` accepts `sf::Window`/`sf::Event` (`engine/Fury/Engine.h:76-102`), `InputUtil` stores SFML key/mouse enums and a window (`engine/Fury/InputUtil.h:34-116`), and `RHIDevice` receives `sf::WindowBase*` (`engine/Fury/RHI/RHIDevice.h:16-23`). RmlUi has a handwritten SFML translator (`engine/Fury/GameUI.cpp:101-214`), ImGui uses `imgui_impl_sfml3`, and Lua exposes the numeric SFML key values (`engine/Fury/LuaBindings.cpp:2659-2665,2736-2803`). Those script-visible values are compatibility contracts even though native event types should not be.

Startup also assumes OpenGL: `examples/main.cpp:797-810` creates an SFML GL window and `Engine::Initialize` loads GL functions before final RHI selection (`engine/Fury/Engine.cpp:283-370`). OpenGL presents through `sf::Window::display`, Vulkan uses SFML surface helpers, Metal attaches a layer through an NSWindow bridge, and render-thread handoff calls `setActive` (`engine/Fury/RenderThread.cpp:68-105,173-225`). SFML has no Emscripten window backend in its platform source selection.

SDL2 is a suitable second backend because it supplies native Windows/macOS windows, GL contexts, native handles, Vulkan helpers, Metal views, and a mature Emscripten port. It is not a GPU abstraction and no SDL renderer is introduced.

## Goals / Non-Goals

**Goals:**

- Engine-owned window/event/input types with no SFML/SDL/OS event types at public engine, UI, or RHI boundaries.
- Separate logical size, drawable pixels, scale, native handles, and optional GL context operations.
- Behavior-preserving SFML adapter and a working native SDL2 adapter for runtime and editor.
- Lazy graphics initialization so non-GL RHIs do not require a dormant GL context and OpenGL fallback remains possible.
- Stable Lua key names/values, focus behavior, RmlUi input, render-thread handoff, and native screenshot parity.

**Non-Goals:**

- WebGPU, Emscripten, SDL3, SDL GPU/render APIs, mobile, or removing SFML.
- Runtime switching of window backends or scene/pak/settings format changes.
- Replacing every SFML utility in third-party code; only engine boundaries and small utilities such as clocks are migrated.

## Decisions

### D1. One engine-owned platform contract

Add `engine/Fury/Platform/` with:

- `PlatformWindow`: lifecycle, `PollEvent`, logical/drawable sizes, focus, cursor visibility/grab/warp, text-input start/stop, clipboard, and native-handle query.
- `PlatformEvent`: close, resize, focus, enter/leave, key, mouse button/move/wheel, and Unicode text payloads. Backend adapters translate native events before engine consumers see them.
- Canonical key/button/modifier enums. The SFML adapter maps its values directly where possible; SDL uses a mapping table. `LuaBindings` keeps its existing exported numeric values through one explicit conversion table rather than exporting a native enum accidentally.
- `NativeWindowDesc`: an enum plus pointer-width HWND/NSView/display fields. It contains no `SDL_SysWMinfo`, SFML, or RHI types.
- A null/headless input path for `fury exec` and disconnected joystick tests.

The alternative of translating SDL into `sf::Event` would reduce edits but keep SFML headers and semantics at every boundary, including a future browser build. It is rejected except for preserving numeric values at the Lua compatibility edge.

### D2. Window/events and GPU context operations are related but separate

`PlatformWindow` owns the native window and event pump. An optional `PlatformGLContext` interface owns `MakeCurrent(bool)`, GL version/settings, proc-address loading, swap interval, and `Present`. Non-GL RHIs consume `NativeWindowDesc`; they never call window-library methods.

`WindowCreateDesc` requests `GraphicsApi::None` or `GraphicsApi::OpenGL`. SDL can attach a GL context to its existing window. SFML uses `sf::WindowBase` for no-GL and an `sf::Window` for GL, so enabling GL after a non-GL attempt can recreate the native window inside the SFML adapter. Native surface lifetime is explicit and independent of event translation.

This avoids adding Vulkan/SDL/Metal methods to shared engine code. SDL Vulkan helpers and `SDL_Metal_CreateView` may be used inside the SDL/surface bridge, but only backend-neutral handles escape.

### D3. Native window creation moves to graphics initialization

Split engine initialization into core services and window/graphics initialization:

1. Entry point selects the window backend from CLI/environment and constructs the adapter without requiring a native GL context.
2. Core engine/Lua/pak initialization runs without loading desktop GL.
3. `Engine::InitGraphics` resolves the RHI, creates the native window in None or OpenGL mode, initializes focus/UI, and creates the RHI device.
4. Only OpenGL device initialization calls `gl::LoadGLFunctions`. Non-GL version queries return empty/0.
5. If a non-GL device/probe fails, the device is destroyed and the adapter enables/recreates an OpenGL window before the existing OpenGL probe. Probe-only resources are rebuilt; no game GPU generation is reused across the context recreation.

Delaying native creation until final RHI selection avoids constructing the wrong context merely because a boot scene selects Metal/Vulkan later. Any pre-`Engine.run` scene/UI loading retains the existing device-free/deferred-upload behavior. Window-dependent initialization is audited and moved after native creation rather than receiving a dummy SFML window.

### D4. SFML is the reference adapter and remains the default

The SFML adapter initially wraps current behavior with no SDL edits in the same task. GL negotiation, macOS backing-scale behavior, native dialog focus workarounds, and default startup remain unchanged. Subsequent RHI changes replace direct `sf::WindowBase*` parameters with `PlatformWindow`/native descriptors.

This gives a rollback and an A/B reference at every step. Selecting no `--window` option must never select SDL implicitly.

### D5. SDL2 is a complete native adapter, not an SDL renderer

Vendor a pinned `libsdl-org/SDL` SDL2 release with `FURY_WINDOW_BACKEND_SDL`. Use `SDL_MAIN_HANDLED`/`SDL_SetMainReady` so the existing entry point and Windows subsystem behavior do not change. Build SDL without unrelated subsystems where practical.

- OpenGL: `SDL_GL_CreateContext`, `SDL_GL_MakeCurrent`, `SDL_GL_GetProcAddress`, `SDL_GL_SetSwapInterval`, `SDL_GL_SwapWindow`.
- Non-GL: create the SDL window without `SDL_WINDOW_OPENGL`; query `SDL_SysWMinfo` inside the adapter and expose native handles.
- macOS: use an SDL Metal view/layer where appropriate and retain it for the surface lifetime.
- Events: translate SDL keycodes/scancodes, precise wheel, text, focus, and display/drawable changes into canonical events.
- Editor: vendor the matching upstream `imgui_impl_sdl2` adapter. Its input can be fed from canonical events or initialized behind the SDL adapter; no SDL types leak into editor code. RmlUi uses the common canonical mapping, with RmlUi's SDL backend only as a mapping reference.

Native RmlUi FreeType can continue coming from the existing native SFML Graphics dependency in this change; the web change replaces that host-specific arrangement with Emscripten's FreeType port.

### D6. Input behavior is tested at the canonical seam

Move `Engine::HandleEvent`, `InputUtil`, and GameUI to canonical events while preserving existing reset/seed behavior. Validate unknown keys before array indexing in both the adapter and engine boundary. Keep logical position, drawable size, and scale distinct so SDL `SDL_GetWindowSize` and `SDL_GL_GetDrawableSize` are not interchanged.

Replace remaining engine `sf::Clock` use with `std::chrono`; this is mechanical and avoids a leftover SFML System dependency. Cursor, relative mouse, text input, and clipboard are part of the interface because the custom ImGui SFML backend already uses them.

### D7. Thread rules remain explicit

Native event pumping and window-library size/focus calls stay on the game thread. The game thread snapshots logical/drawable dimensions for the packet. GL `MakeCurrent(false/true)` implements the existing render-thread handoff, and presentation occurs on the GL-owning thread. Native NSView/CAMetalLayer setup follows the existing main-thread/render-thread split; no SDL or AppKit getter is called from the render thread.

### D8. CMake builds both adapters in validation configurations

Keep SFML required for native default/editor dependencies. Add SDL as an explicit pinned submodule and source list, not a glob. Validation builds compile both adapters and select at startup; a minimal build may disable SDL. The browser build later selects SDL and disables native SFML entirely.

### D9. Migration is interface-first with parity gates

1. Add canonical types and an SFML adapter while preserving the current startup path.
2. Move input/GameUI/Lua conversion and replace clocks; run headless tests.
3. Move GL loading and native window creation behind lazy graphics initialization; migrate GL context handoff and native RHI surfaces.
4. Add SDL window/GL/events/native handles, then ImGui SDL2.
5. Run SFML A/B after each phase and SDL parity only after the corresponding SFML phase is green.

Rollback is `--window=sfml` or configuring SDL off. Shared scene/pak/shader formats never change.

## Risks / Trade-offs

- [Lua key values change silently] -> Preserve an explicit script-value mapping and run keyboard/joystick Lua tests under both adapters.
- [Lazy window creation exposes hidden pre-graphics dependencies] -> Split core/window initialization deliberately and run pre-`Engine.run` scene, RmlUi, texture, and pak tests before SDL work.
- [OpenGL fallback recreates an SFML window/context] -> Restrict recreation to failed device/probe initialization, rebuild probe resources, and test native fallback under both adapters.
- [SDL native view or Metal helper dies before the RHI surface] -> Encode ownership in the adapter/surface bridge and soak resize/shutdown under ASAN and RHI validation.
- [Focus and IME behavior differs across native libraries] -> Keep per-event bounds checks, canonical focus reset/seed tests, and an interactive Windows IME checklist.
- [Render-thread OS calls crash on macOS] -> Use game-thread size/handle snapshots and test threaded startup, resize, and shutdown.
- [Two adapters increase maintenance] -> Keep the interface limited to observed consumers and require both in native validation; do not add speculative APIs.
- [SDL editor support expands scope] -> Reuse upstream `imgui_impl_sdl2` and common events rather than writing a second editor input path; SFML remains the supported fallback.

## Migration Plan

Land the change in the D9 phases with SFML green at every phase. Native defaults do not change. WebGPU starts only after native handles and lazy GL initialization are available on both adapters; Emscripten starts only after SDL native input/window semantics are verified. Any SDL-specific regression can be shipped disabled without reverting the interface or SFML fixes.

## Open Questions

- Exact SDL2 release pin and minimal CMake component set; select a stable SDL2 release during dependency bring-up and record the commit in the task evidence.
- Whether SDL Vulkan helpers or direct native-handle surface creation is smaller on each host; keep this inside the surface bridge and validate both SFML and SDL without changing the public contract.
