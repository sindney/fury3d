# rhi-backend-vulkan delta

## MODIFIED Requirements

### Requirement: VulkanRHI SHALL implement the RHI over Vulkan

The Vulkan backend SHALL provide instance/device creation with the extensions required for swapchain and the engine's feature set, a swapchain over the active window-platform backend's native handles, per-frame command buffers recorded from RHI command lists, graphics pipelines from SPIR-V shader modules plus RHI pipeline state, and fences/semaphores for frame pacing and readbacks. Window-library-specific surface helpers SHALL remain inside the window adapter or Vulkan backend and SHALL NOT appear in shared engine code. Debug builds SHALL enable the Vulkan validation layers when available.

#### Scenario: Vulkan boots and renders

- **WHEN** the engine starts with `--rhi=vulkan` on a Vulkan-capable Windows/Linux machine (or macOS with MoltenVK present)
- **THEN** the engine logs the selected `vulkan` backend and renders frames through the Vulkan swapchain

#### Scenario: SDL native handles create the same surface contract

- **WHEN** Vulkan starts with `--window=sdl` on a supported host
- **THEN** the surface is created from SDL-provided native handles without SFML calls

#### Scenario: Validation layers in debug

- **WHEN** a debug build runs with `--rhi=vulkan` and validation layers are installed
- **THEN** validation is enabled and a deliberate misuse is reported in the log
