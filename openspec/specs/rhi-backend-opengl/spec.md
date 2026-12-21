# rhi-backend-opengl

## Purpose

The OpenGL RHI backend: the existing GL renderer ported behind the RHI interfaces with no behavior change, always built and always available as the fallback backend.

## Requirements

### Requirement: OpenGLRHI SHALL implement the RHI over the existing OpenGL renderer

The OpenGL backend SHALL port the current GL renderer behind the RHI interfaces with no behavior change: a core-profile context negotiated 4.6 down to 3.3 through the active window-platform backend, the custom GL loader, runtime GLSL source compilation, name-based uniforms via `glGetUniformLocation` (including the location-cached path), and the existing SSBO/divisor-VBO dual path gated on GL 4.3. It SHALL be built on every native platform and SHALL always be available as the native fallback backend.

#### Scenario: Full test suite passes under OpenGLRHI

- **WHEN** the headless Lua test suite runs with `--rhi=opengl` under each native window backend
- **THEN** every test that passed before the migration passes, with equivalent rendered output

#### Scenario: GL 4.3 SSBO path preserved

- **WHEN** instanced vegetation renders on a GL 4.3+ context
- **THEN** the SSBO instance path is used, and on a GL 3.3-4.2 context the divisor-VBO path is used, exactly as before

### Requirement: OpenGLRHI SHALL present through the SFML window

The OpenGL swapchain SHALL wrap the active window backend's GL activation, vertical-sync, and presentation operations, preserving current vsync and render-thread handoff behavior. SFML SHALL remain the default backend; SDL SHALL provide equivalent behavior when selected.

#### Scenario: Default window creation remains SFML for OpenGL

- **WHEN** the engine boots with `--rhi=opengl` and no window selection
- **THEN** SFML creates the window and GL context as before, including macOS backing-scale handling

#### Scenario: SDL presents through the same RHI contract

- **WHEN** the engine boots with `--window=sdl --rhi=opengl`
- **THEN** SDL owns the window/context operations and the same OpenGL RHI presents correct frames

### Requirement: OpenGLRHI SHALL consume GLSL shader sources

The OpenGL backend SHALL compile shaders from GLSL source at load time (directly or from DDC-cached source entries), preserving the stage-split injected defines (`VERTEX_SHADER`/`FRAGMENT_SHADER`/...), the `#include` preprocessor, and JSON-declared permutation defines.

#### Scenario: Permutation defines produce distinct programs

- **WHEN** the gbuffer shader is compiled with and without `SKINNED_MESH`
- **THEN** two distinct programs result, as today
