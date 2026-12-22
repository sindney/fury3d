# add-webgpu-rhi

## Why

A WebGPU backend is the only portable path to modern GPU rendering in browsers, and Fury3D's existing RHI, reflection-driven uniforms, DDC, and pak pipeline make it feasible without redesigning the renderer. Native Dawn support comes first so the backend and WGSL artifacts can be debugged with the existing native automation before browser deployment is attempted.

## What Changes

- Add a `WebGPURHI` backend for the `fury` runtime on native Windows and macOS using a pinned Dawn implementation and the window-platform interface from `add-window-platform-abstraction`.
- Implement device/surface/frame lifecycle, buffers, textures, samplers, render targets, graphics pipelines, command recording, pass ordering, mip generation, blits, readbacks, and deferred resource retirement required by the core renderer.
- Extend the shader compiler with WGSL output through the existing GLSL -> Slang/SPIR-V path followed by Tint, retaining versioned reflection sidecars and DDC/pak caching. WebGPU binding metadata accounts for separate texture/sampler bindings and the lack of portable push constants.
- Emulate name-based loose uniforms with reflected CPU shadows and uniform-buffer allocations; bind groups are generated and cached from reflection plus bound resources.
- Report WebGPU's actual limits and features. Portable [0,1] depth, viewport/Y handling, compressed-format support, and comparison samplers are validated rather than assumed.
- Support the basic deferred renderer with HDR off and on: whole-mesh/static/skinned/instanced draws, direct lighting and existing shadows, sky/transparency/particles, postprocessing, and RmlUi as exercised by the selected acceptance scenes.
- Add `webgpu` to native runtime selection and cook/package target lists. Native initialization failure retains the logged OpenGL fallback.
- Explicitly report compute/SSBO-driven lighting, GPU cluster rendering, indirect-count rendering, and visibility-buffer rendering as unavailable and use their existing non-compute and whole-mesh deferred fallbacks. These features are not ported to WebGPU in this change.
- Keep native editor/ImGui support, browser execution, and Emscripten integration out of this change.

## Capabilities

### New Capabilities

- `rhi-backend-webgpu`: native Dawn device/surface/resources/pipelines/bind groups, WebGPU capability reporting, and basic deferred rendering parity.

### Modified Capabilities

- `rhi-selection`: native runtime backend names and support matrices gain `webgpu`; unsupported editor selection and compiled-out behavior are defined.
- `shader-cross-compile`: the compiler, reflection, DDC keys, runtime loading, and permutation gates gain a WGSL target with a documented basic-renderer support set.
- `asset-cooking`: cook/package accept `webgpu`, emit WGSL plus reflection artifacts, and exclude explicitly unsupported GPU-driven permutations from this target.
- `furye-cli`: shaderc/cook/package argument validation and reports recognize the WebGPU target and its supported shader set.

## Impact

- **Code**: new `engine/Fury/RHI/WebGPU/` backend, shader compiler/reflection schema, backend registry and startup probe, runtime shader cache, cook/package discovery, and native render tests.
- **Dependencies**: pinned Dawn and Tint built with minimal required components; no new shader authoring language and no runtime GLSL compiler in packaged games.
- **Build**: new `FURY_RHI_WEBGPU` and host Tint options, explicit source lists, Dawn runtime staging, and native Windows/macOS build lanes.
- **APIs**: the shared RHI contract remains unchanged. WebGPU-only limits are exposed through existing capability queries; no native indirect or 64-bit atomic capability is advertised.
- **Performance**: bind-group creation and dynamic uniform uploads are new costs; ring allocation and caches are required, with startup and frame-time measurements recorded.
- **Out of scope**: browser export, SDL/window refactoring, editor ImGui on WebGPU, compute/SSBO lighting, GPU cluster/visibility/indirect-count paths, ray tracing, mesh shaders, push constants, and mobile-specific texture targets.
