# Proposal

## Why

Fury3D has no native Direct3D backend, leaving Windows without a first-class option for drivers and workflows where D3D12 is the best-supported modern API. The existing mid-level RHI, Slang shader pipeline, DDC/pak packaging, and capability-gated renderer provide the seams needed to add D3D12 without forking shared rendering code.

## What Changes

- Add a Windows `D3D12RHI` backend with DXGI swapchains for SFML and SDL windows, explicit resource-state transitions, frame pacing, deferred resource retirement, debug diagnostics, and device-removed handling.
- Implement the complete existing RHI resource and command surface: buffers, textures and views, samplers, render targets, graphics and compute pipelines, draws, dispatches, barriers, blits, mip generation, and synchronous readbacks.
- Extend the Slang-based compiler with signed DXIL artifacts and D3D12-specific reflection for register spaces, root parameters, descriptor tables, vertex inputs, uniform defaults, and storage resources. Cook/package remains headless and packaged execution never invokes Slang or DXC.
- Emulate loose uniforms with reflected CPU shadows and aligned constant-buffer arenas. Generate and cache root signatures, descriptor tables, and pipeline state objects from reflection and immutable RHI state.
- Support native runtime and editor rendering, including native ImGui, RmlUi, viewport readbacks, and the existing startup shader/draw/readback probe and logged OpenGL fallback.
- Implement compute/SSBO rendering, clustered lighting, indexed indirect execution with GPU-written counts, and a D3D12-owned per-draw identity path for mesh-cluster rendering.
- Add `d3d12` to native Windows backend selection, game/editor settings, shaderc, cook, and package target lists through a `FURY_RHI_D3D12` build option. OpenGL remains the platform default and no runtime backend switching is introduced.
- Add native D3D12 shader, resource, synchronization, indirect, UI, packaged-run, image-parity, resize, shutdown, and soak validation. Existing backend behavior and artifact formats remain supported.

## Capabilities

### New Capabilities

- `rhi-backend-d3d12`: Windows D3D12 device/swapchain/resources/pipelines, root-signature and descriptor binding, synchronization, editor/runtime rendering, and validated compute, cluster, and indirect support.

### Modified Capabilities

- `rhi-abstraction`: native API confinement and neutral indirect-batch semantics explicitly include D3D12.
- `rhi-selection`: native Windows runtime/editor support matrices and compiled-in backend enumeration gain `d3d12`.
- `shader-cross-compile`: the compiler, reflection schemas, DDC keys, runtime loading, and permutation gates gain signed DXIL and D3D12 binding metadata.
- `asset-cooking`: cook/package discover and emit D3D12 DXIL/reflection artifacts, including cluster and indirect-conversion variants required by enabled rendering paths.
- `furye-cli`: shaderc/cook/package argument validation and reports recognize the `d3d12` target.

## Impact

- **Code**: new `engine/Fury/RHI/D3D12/` backend; backend registry and startup probes; shader compiler/cache/reflection; cook/package discovery; native ImGui and RmlUi integration; focused native and render tests.
- **Dependencies**: Windows SDK D3D12/DXGI libraries plus a pinned DXC runtime for host-side DXIL generation and signing. Packaged games load DXIL and do not deploy compiler libraries.
- **Build**: Windows-only backend sources and `FURY_RHI_D3D12`, explicit CMake source lists, host DXC staging, and `d3d12`/`dxgi` linkage.
- **APIs**: the shared mid-level RHI and name-based uniform API remain unchanged. D3D12 limits and optional shader/hardware features are exposed through existing capability queries only after validation.
- **Performance**: root-signature/PSO creation, descriptor writes, upload arenas, and resource transitions add backend costs; caching, bounded descriptor heaps, and measured startup/frame-time behavior are required.
- **Out of scope**: visibility-buffer code, activation, artifacts, and acceptance, non-Windows D3D12 execution, D3D11, DXR/ray tracing, mesh shaders, work graphs, a bindless or render-graph redesign, runtime RHI switching, and rewriting the existing GLSL shader inventory in a new authoring language. Other backends' existing visibility behavior is unchanged.
