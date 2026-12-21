# rhi-backend-metal delta

## MODIFIED Requirements

### Requirement: MetalRHI SHALL implement the RHI over Metal on macOS

The Metal backend SHALL provide device creation, a `CAMetalLayer` swapchain attached to the active window backend's native `NSView` or Metal view, command buffers/encoders recorded from RHI command lists, and pipeline states from MSL shader libraries plus RHI pipeline state. Native view/layer helper lifetimes SHALL be explicit, and render-thread code SHALL NOT call SFML, SDL, or AppKit window methods. Metal sources SHALL live in Objective-C++ translation units compiled only on Apple platforms.

#### Scenario: Metal boots and renders on macOS

- **WHEN** the engine starts with `--rhi=metal` on macOS
- **THEN** the engine logs the selected `metal` backend and renders frames through the CAMetalLayer swapchain

#### Scenario: SDL Metal view remains valid

- **WHEN** Metal starts, resizes, and shuts down with `--window=sdl`
- **THEN** the SDL-owned native view and Metal-owned layer remain valid for the full swapchain lifetime
