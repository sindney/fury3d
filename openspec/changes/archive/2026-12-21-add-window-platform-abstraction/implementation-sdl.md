# add-window-platform-abstraction - SDL implementation evidence

Recorded 2026-12-21 on macOS arm64 (Apple M4 Pro). Native Windows source paths are implemented but a native Windows build and interactive acceptance remain open.

## Dependency pins

- SDL2: `libsdl-org/SDL` tag `release-2.30.5`, commit `2eef7ca475decd2b864214cdbfe72b143b16d459`, submodule at `engine/ThirdParty/SDL`.
- ImGui SDL2 backend: `ocornut/imgui` tag `v1.92.8`, commit `8936b58fe26e8c3da834b8f60b06511d537b4c63`; `imgui_impl_sdl2.cpp/.h` vendored unchanged. This matches the repository's ImGui 1.92.8 sources.
- `FURY_WINDOW_BACKEND_SDL` defaults ON for native validation and can be disabled. SFML remains linked and remains the default runtime backend.
- SDL2 is static, with video/events/joystick enabled and audio/haptic/sensor disabled. `SDL_MAIN_HANDLED` is defined and the adapter calls `SDL_SetMainReady`; SDL2main and SDL renderer APIs are not used.

## Implementation

- `SDLEventTranslation.cpp` provides pure SDL/canonical event conversion in both directions. SDL headers are limited to the SDL adapter, its tests, and the upstream SDL ImGui backend.
- `SDLPlatformWindow.cpp` implements non-GL and OpenGL windows, 4.6-to-3.3 core negotiation, proc loading, activation, vsync, presentation and frame limiting, logical/drawable size and scale, cursor, text input, UTF-8 clipboard, joystick snapshots, close/recreation, and native descriptors.
- macOS non-GL windows use `SDL_WINDOW_METAL` alone. SDL2 rejects the combination of `SDL_WINDOW_VULKAN | SDL_WINDOW_METAL` as conflicting flags. SDL Metal view/layer helpers live until `Close`, after RHI destruction, and populate `NativeWindowDesc.View/Layer`.
- `PlatformImGui.cpp` dispatches lifecycle and event delivery to SFML or SDL. The SDL path calls `ImGui::DestroyPlatformWindows()` before `ImGui_ImplSDL2_Shutdown()` so the main viewport's SDL window ID does not trip ImGui's shutdown assertion.
- `sdl-input-smoke` uses a real SDL window and SDL event queue to check key repeat/modifiers, Unicode, focus, resize/display changes, logical/drawable sizes, cursor warp/visibility/grab calls, UTF-8 clipboard, and RmlUi hover capture/background behavior. RmlUi checks drain queued cursor-warp events before evaluating the final hover.

## Build and synthetic tests

```bash
cmake -S engine -B build-sdl -DFURY_RUNTIME_OUTPUT_DIR=/tmp/fury-sdl-bin
cmake --build build-sdl --target sdl_event_translation_tests platform_window_tests -j2
cmake --build build-sdl --target fury furye furye-cli -j2
./build-sdl/sdl_event_translation_tests
./build-sdl/platform_window_tests
```

All completed successfully. SDL translation tests cover every canonical key `0..100`, unknown/out-of-range keys, all five mouse buttons, precise and flipped wheel values, multi-codepoint UTF-8 and round trips, focus, enter/leave, resize/display change, and close.

Logs: `/tmp/fury-sdl-build/configure.log`, `build-tests.log`, and `build-binaries.log`.

The isolated runtime uses `/tmp/fury-sdl-bin/{Resource,Projects,Cache}` symlinks to `examples/` for executable-relative cluster payload and cook asset resolution. Existing `examples/fury*` binaries were not replaced.

## Live smoke evidence

- `FURY_WINDOW=sdl /tmp/fury-sdl-bin/fury render-thread-smoke 10`: PASS, GL 4.1 core, 10 frames presented from the render thread.
- `FURY_WINDOW=sdl /tmp/fury-sdl-bin/fury metal-visibility-smoke`: PASS, including packed64, resize, software cluster and hardware cluster checks; no GL context is created.
- `FURY_WINDOW=sdl /tmp/fury-sdl-bin/fury vulkan-visibility-smoke`: PASS, `compat32-two-pass`; no GL context is created.
- `/tmp/fury-sdl-bin/fury sdl-input-smoke`: PASS, log `/tmp/fury-sdl-build/sdl-input-smoke.log`.
- SDL/OpenGL `feature_hdr_on`, frame 5, render-thread off: `SCENARIO_SEMANTIC_OK`, valid `/tmp/fury-sdl-build/sdl-feature-opengl.png`, clean shutdown.
- SDL/Metal `feature_hdr_on`, frame 5, render-thread off: `SCENARIO_SEMANTIC_OK`, valid `/tmp/fury-sdl-build/sdl-feature-metal.png`, clean shutdown.
- SDL editor/OpenGL, frame 5, render-thread off: valid `/tmp/fury-sdl-build/sdl-editor-opengl.png`, clean shutdown.
- `FURY_WINDOW=sfml ... render-thread-smoke 3`: PASS after the shared ImGui dispatcher integration.
- `FURY_WINDOW=unknown ... render-thread-smoke 1`: warning names the unknown value and SFML fallback, then PASS. The earlier SDL-disabled build also verified compiled-out SDL fallback to SFML.

Runtime logs and captures are under `/tmp/fury-sdl-build/`.

## Open host validation

- Native Windows compile/run, Win32 IME behavior, physical gamepad mapping, multi-monitor DPI transitions, and interactive editor text/focus acceptance remain open for a Windows host.
- Full SDL/SFML HDR parity, SDL non-GL windowed scenes, forced fallback, repeated startup/resize/shutdown, and ASAN lanes are covered by the remaining group 5 tasks rather than claimed here.
