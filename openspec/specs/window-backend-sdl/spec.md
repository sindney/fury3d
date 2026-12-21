# window-backend-sdl Specification

## Purpose

The SDL2 native window backend: vendored SDL2 integration alongside SFML, OpenGL and non-GL native window creation, canonical input translation, native RHI surface handles, ImGui integration, and parity/lifetime validation.

## Requirements

### Requirement: SDL2 SHALL be vendored without replacing SFML

The repository SHALL vendor a pinned SDL2 release and expose `FURY_WINDOW_BACKEND_SDL` in CMake. Native validation builds SHALL compile both SFML and SDL adapters. SDL2 SHALL provide windowing, events, and optional OpenGL contexts only; it SHALL NOT replace any RHI renderer. SDL's entry-point wrapping SHALL be disabled or handled without changing the engine's existing `main` contract.

#### Scenario: Clean native configure

- **WHEN** a developer configures with SDL enabled on Windows or macOS
- **THEN** both window backends build and SFML remains the default selection

### Requirement: SDL SHALL create OpenGL and non-GL native windows

The SDL adapter SHALL create resizable OpenGL core-profile windows with negotiated versions and non-GL windows for explicit RHIs. It SHALL expose drawable size, logical size, native handles, GL activation, proc-address loading, swap interval, and presentation through the platform interface.

#### Scenario: SDL OpenGL startup

- **WHEN** `fury --window=sdl --rhi=opengl` starts
- **THEN** SDL creates the GL context and the existing OpenGL RHI renders through it

#### Scenario: SDL Metal startup

- **WHEN** `fury --window=sdl --rhi=metal` starts on macOS
- **THEN** no GL context is created and Metal receives a valid native view/layer

### Requirement: SDL input translation SHALL cover runtime and editor usage

The adapter SHALL map keyboard, mouse buttons/motion/wheel, Unicode text, focus, close, resize, and display-scale events to canonical platform events. Key repeat, text input, focus resets, invalid keys, and high-precision wheel deltas SHALL preserve the behavior expected by `InputUtil`, ImGui, RmlUi, and Lua.

#### Scenario: Text editing and gameplay input coexist

- **WHEN** a user types into an editor field and then clicks the game viewport
- **THEN** text entry reaches the field, gameplay key state is correct after focus changes, and no SDL key value escapes into engine arrays

### Requirement: SDL native handles SHALL support every enabled native RHI surface

The adapter SHALL expose the HWND on Windows and NSView or equivalent Metal view on macOS, plus any platform display handles required by Vulkan. Surface-specific ownership SHALL remain in the RHI. SDL helper objects such as an SDL Metal view SHALL remain alive for at least the associated surface lifetime.

#### Scenario: Vulkan and Metal surfaces remain valid

- **WHEN** a non-GL RHI creates, resizes, and destroys its surface under SDL
- **THEN** native handles remain valid for the entire surface lifetime and shutdown produces no validation or use-after-free errors

### Requirement: SDL SHALL integrate with ImGui through the common event path

The SDL adapter SHALL use the pinned upstream `imgui_impl_sdl2` platform backend where appropriate and preserve the engine's existing game-thread UI build and render-thread draw split. ImGui textures and rendering SHALL remain owned by the active RHI.

#### Scenario: Editor works under SDL

- **WHEN** the native editor starts with `--window=sdl`
- **THEN** editor windows, text fields, mouse interaction, viewport resize, and RmlUi documents receive input without an SFML event dependency

### Requirement: SDL SHALL pass native parity and lifetime validation

The canonical basic deferred scene SHALL render under SDL/OpenGL within the established image tolerance of SFML/OpenGL. Render-thread and AddressSanitizer runs SHALL complete without context, event-queue, native-view, or shutdown lifetime errors.

#### Scenario: Repeated SDL startup and shutdown

- **WHEN** the SDL runtime starts and closes repeatedly with render threading on and off
- **THEN** every run exits cleanly and produces no new sanitizer or RHI validation report
