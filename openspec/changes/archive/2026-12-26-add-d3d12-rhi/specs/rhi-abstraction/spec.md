# Spec Delta

## MODIFIED Requirements

### Requirement: The engine SHALL route all rendering through a backend-agnostic RHI API

All engine and editor rendering SHALL go through the RHI interfaces in `engine/Fury/RHI/`: a global `RHIDevice` plus ref-counted resource handles (`RHITexture`, `RHIBuffer`, `RHISampler`, `RHIShaderModule`, `RHIGraphicsPipeline`, `RHIRenderTargetSet`) and an `RHICommandList` for draw/dispatch/blit/readback work. Engine and editor code outside `engine/Fury/RHI/` backends and their native UI adapters SHALL NOT call platform graphics APIs directly.

#### Scenario: No raw GL calls outside the OpenGL backend

- **WHEN** the migration phases complete and `engine/Fury` is searched for direct `gl*` calls
- **THEN** matches exist only inside the OpenGLRHI backend sources and the GL loader

#### Scenario: No raw D3D12 calls outside the D3D12 backend

- **WHEN** shared engine and editor rendering code is searched for D3D12 or DXGI API calls
- **THEN** matches exist only inside the D3D12 backend and its native UI adapter

#### Scenario: Engine enums are the canonical state model

- **WHEN** pipeline state (compare mode, blend mode, cull mode, texture format) is specified by engine code
- **THEN** it uses engine enums from the RHI headers, and each backend maps them to its API constants internally

### Requirement: The RHI SHALL represent backend-neutral indexed indirect batches

The RHI SHALL define a canonical indexed indirect argument layout containing `indexCount`, `instanceCount`, `firstIndex`, `vertexOffset`, and `firstInstance`, plus an indirect batch abstraction containing argument storage, optional GPU count storage, maximum capacity, graphics pipeline, and batch bindings. Command recording SHALL provide a backend preparation step and indexed indirect execution. Backend preparation SHALL convert the neutral representation when required; engine code outside RHI backends SHALL NOT call native indirect APIs.

#### Scenario: Shared renderer records an indirect batch

- **WHEN** the cluster renderer prepares and records a valid indirect batch
- **THEN** it uses only RHI buffer, pipeline, binding, preparation, and execution APIs
- **AND** Vulkan, Metal, and D3D12 backends receive the same neutral argument semantics
