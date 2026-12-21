# add-window-platform-abstraction - tasks

Implement in design D9 order. SFML must remain green before each SDL phase; do not start `add-webgpu-rhi` until groups 1-6 are complete.

## 1. Baseline and platform contract

- [x] 1.1 Record the current native headless suite, feature HDR-off/on references, non-GL smoke availability, and input/focus/IME checklists as the A/B baseline
- [x] 1.2 Add `engine/Fury/Platform/` canonical window/event/key/button/modifier/size/native-handle types and a null/headless input path; preserve explicit Lua numeric key-value mappings
- [x] 1.3 Define `PlatformWindow`, optional `PlatformGLContext`, backend factory, `WindowCreateDesc`, and startup resolution for `--window=sfml|sdl` and `FURY_WINDOW`, defaulting to SFML
- [x] 1.4 Add unit tests for unknown/out-of-range keys, canonical focus/reset/seed events, logical-vs-drawable sizes, null input, and disconnected joystick defaults

## 2. SFML adapter and input migration

- [x] 2.1 Implement the SFML `PlatformWindow`/GL-context adapter around the existing window creation, event, focus, clipboard/cursor, native-handle, vsync, and present behavior
- [x] 2.2 Move `Engine::HandleEvent` and `InputUtil` to canonical events while preserving bounds checks, focus bootstrap, transient resets, cursor seeding, and Lua signals
- [x] 2.3 Convert GameUI/RmlUi to the canonical key/modifier/text/mouse mapping and remove SFML event types from its public boundary
- [x] 2.4 Keep the custom SFML ImGui adapter behind the SFML platform implementation and replace remaining engine `sf::Clock` use with `std::chrono`
- [x] 2.5 Run the native headless, Lua input/joystick, GameUI, and SFML/OpenGL smoke suites and resolve all behavior differences before adding SDL

## 3. Lazy graphics startup and RHI surface migration

- [x] 3.1 Split core initialization from native window/graphics initialization so final RHI selection can choose None or OpenGL mode before native context creation; audit pre-`Engine.run` scene, UI, texture, and pak loading
- [x] 3.2 Move `gl::LoadGLFunctions` and GL version queries into OpenGL initialization and make non-GL startup avoid desktop GL loading entirely
- [x] 3.3 Migrate OpenGL device/present and render-thread `setActive` handoff to `PlatformGLContext`, preserving vsync, single-threaded execution, and teardown ownership
- [x] 3.4 Implement non-GL-to-OpenGL fallback window/context recreation, rebuilding probe resources and logging each step without retaining resources from the failed device
- [x] 3.5 Migrate Vulkan surface creation to backend-neutral native handles and keep SFML-specific helpers inside the adapter/Vulkan bridge
- [x] 3.6 Migrate Metal CAMetalLayer creation to the native-view descriptor with explicit view/layer lifetime and no render-thread SFML/AppKit getters
- [x] 3.7 Verify SFML OpenGL, Vulkan, and Metal startup/render/shutdown plus forced non-GL fallback, including render-thread on/off and no dormant GL context for non-GL boot

## 4. SDL2 native backend

- [x] 4.1 Vendor a pinned SDL2 release with `FURY_WINDOW_BACKEND_SDL`, explicit source lists, `SDL_MAIN_HANDLED` entry-point handling, and native Windows/macOS builds that also retain SFML
- [x] 4.2 Implement SDL non-GL and OpenGL window creation, 4.6-to-3.3 negotiation, GL activation/proc loading/vsync/present, logical size, drawable size, and scale queries
- [x] 4.3 Implement SDL event translation for keyboard, mouse, precise wheel, Unicode text, focus, enter/leave, resize/display scale, close, cursor grab/warp/visibility, text input, and clipboard
- [x] 4.4 Implement SDL native-handle/surface bridges for Vulkan and macOS Metal, retaining SDL Metal helpers for the complete RHI surface lifetime
- [x] 4.5 Vendor the matching upstream `imgui_impl_sdl2` backend and integrate editor input/lifecycle without leaking SDL types into editor or GameUI code
- [x] 4.6 Implement compiled-out/unknown SDL selection diagnostics and SFML fallback; add help text and build/startup logging for the active window backend

## 5. SDL correctness and native parity

- [x] 5.1 Add synthetic SDL-to-canonical event tests and live SDL smoke checks for text, key repeat, focus, resize/DPI, RmlUi capture, cursor, and clipboard behavior
- [x] 5.2 Run the complete native headless suite with `--window=sdl`, including joystick, scene/physics, RmlUi layout, pak, and streaming tests
- [x] 5.3 Compare SDL/OpenGL and SFML/OpenGL feature HDR-off/on captures with render threading on and off using established semantic checks and image tolerances
- [x] 5.4 Boot and render a supported non-GL scene through SDL/Vulkan and SDL/Metal where available, validating resize, surface lifetime, and clean shutdown
- [x] 5.5 Exercise native OpenGL fallback from a failed non-GL device under SDL and verify the fallback frame and log rather than accepting a crash or blank window
- [x] 5.6 Run repeated SDL startup/resize/shutdown and representative ASAN lanes with render threading on/off; fix all new context, event, native-view, and lifetime findings

## 6. Acceptance and documentation

- [x] 6.1 Run the full SFML regression suite to show the abstraction introduced no default-path rendering, input, editor, or packaging regressions
- [x] 6.2 Complete interactive SDL editor acceptance on Windows and macOS where available: text/IME, focus round trips, viewport picking, RmlUi, resize, and render-thread shutdown
- [x] 6.3 Update `docs/ARCHITECTURE.md`, `docs/CLI.md`, and build documentation with the platform contract, startup order, backend selection, native-handle/thread rules, and SDL limitations
- [x] 6.4 Record final test/build evidence and confirm both native window backends are ready for the WebGPU surface consumer and the later Emscripten SDL configuration
