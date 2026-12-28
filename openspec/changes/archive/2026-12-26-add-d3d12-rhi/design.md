# Design

## Context

The RHI already exposes the required seam: one global `RHIDevice`, ref-counted resources, a render-thread `RHICommandList`, immutable and dynamic shader binding, explicit indirect preparation, and capability-driven fallbacks. Vulkan is the closest binding/reference implementation, while Metal demonstrates that backend preparation can preserve canonical indirect semantics through a native representation. Native windows already provide `HWND` without creating a GL context.

The shader front end is fixed to GLSL -> Slang SPIR-V 1.3 followed by matrix-decoration correction (`engine/Fury/ShaderCompiler.cpp:202-311`). Current generic sidecars use an MSL-specific globals size and omit complete sampled-resource bindings (`ShaderCompiler.cpp:338-398`, `ShaderCache.cpp:177-238`). D3D12 therefore needs reflection from its final binary, not another consumer of the MSL layout. SPIRV-Cross already maps descriptor sets to HLSL register spaces (`engine/ThirdParty/SPIRV-Cross/spirv_hlsl.cpp:4355-4364`).

Full runtime/editor support also requires more than clear/present. The generic startup probe otherwise supplies GLSL to unknown backends (`engine/Fury/RHI/RHIBackend.cpp:253-367`), editor UI falls back to OpenGL when native UI initialization fails (`engine/Fury/Gui.cpp:108-150`), and visibility activation is explicitly limited to Vulkan/Metal (`engine/Fury/RHI/RHIVisibilityProbe.cpp:228-245`).

## Goals / Non-Goals

**Goals:**

- Preserve the shared RHI, GLSL source model, name-based bindings, DDC/pak identity scheme, and existing backends.
- Use one deterministic DXIL/binding path for development, cook, and packaged execution.
- Keep core rendering at Shader Model 6.0 and isolate optional features into validated higher-profile artifacts.
- Support bounded multi-frame execution without copying Vulkan's queue-idle lifetime shortcuts.
- Make runtime/editor, compute, and indirect activation depend on native execution evidence.

**Non-Goals:**

- A second direct-Slang-to-DXIL production path, DXBC/FXC output, or runtime HLSL compilation in packaged games.
- Enhanced barriers, bindless descriptor indexing, Agility SDK-only core features, or multi-threaded command recording.
- Persistent native PSO caches or a cooked root-signature format in the initial implementation.

## Decisions

### D1. A native technical spike gates full backend work

Before growing the production backend, prove on one Windows hardware adapter:

- D3D12 device, HWND swapchain, triangle, offscreen target, readback, resize, and debug validation.
- Representative GBuffer, SH9, shadow, UI, compute/SSBO, and postprocess shaders through the complete HLSL/DXIL route.
- Final-DXIL reflection for separated textures/samplers, arrays, globals defaults, vertex semantics, and storage buffers.
- Two consecutive draws with distinct aligned CBV ranges and a material change that cannot reuse stale descriptors.
- Normal/offscreen mesh and fullscreen orientation, including winding and scissor conversion.
- Canonical indirect conversion, per-draw root-constant identity, and GPU count execution.

If core shaders or binding reflection cannot be made correct, stop before full RHI implementation and reassess behind `IShaderCompiler`. Do not implicitly rewrite the shader inventory or enable advanced backend whitelists.

### D2. Reuse the SPIR-V front end, then lower HLSL and compile DXIL

The production route is:

```text
assembled GLSL
  -> Slang SPIR-V 1.3
  -> existing matrix/resource corrections and stage-set rewrite
  -> SPIRV-Cross HLSL
  -> DXC compile, validation, and signing
  -> DXIL + final-DXIL reflection
```

Enable `SPIRV_CROSS_ENABLE_HLSL` and the matching library wherever the shader compiler is built. Core graphics and compute use explicit SM6.0 profiles. Optional diagnostic HLSL may be written by shaderc but is not a pak artifact.

Direct `SLANG_DXIL` would duplicate the established SPIR-V correction and reflection path. DXBC/SM5.1 cannot cover the required compute and indirect feature set. Both are rejected for this change.

### D3. Windows SDK runtime, pinned host DXC, independent build switches

Add `FURY_RHI_D3D12` for Windows runtime/editor backend sources and `FURY_WITH_DXC` for host/development compilation. The backend is enabled by default for native Windows once acceptance lands; other platforms always report it unsupported. Bring-up uses the explicit option before that final switch.

Link the backend to system `d3d12` and `dxgi`. Vendor one pinned DXC distribution and stage `dxcompiler.dll` plus the signing/validation library beside host tools and development binaries that can compile shaders. Do not make DXC depend on Dawn/WebGPU and do not deploy it in packaged games.

New code follows the existing explicit-source layout: `RHID3D12Device`, `D3D12CommandList`, resources/views, enum maps, shader/reflection modules, indirect conversion, and UI adapter under `engine/Fury/RHI/D3D12/`. Native types remain in that directory and its ImGui adapter.

### D4. DXIL artifacts use a final-binary reflection schema

Add `ShaderTarget::D3D12` and `.vert.dxil`, `.vert.offscreen.dxil`, `.frag.dxil`, `.comp.dxil`, and `.refl` artifacts. Keep the normal and offscreen vertex products under the same shader/permutation identity, as with WGSL entry variants.

Add a versioned D3D12 sidecar containing:

- Shader profile and final entry point per stage.
- Resource name, CBV/SRV/UAV/sampler class, register, space, bind count, dimension/comparison properties, and stage visibility.
- Texture-to-sampler pairing and named/numeric storage-buffer identity.
- Final constant-buffer size, member offsets/sizes, and source default bytes.
- Vertex semantic name/index and the declared per-draw root-constant contract.
- Required DXIL feature flags and enough root-layout information to reject limit overflow during cook.

Reflect the validated DXIL container, merge graphics stages by resource identity while OR-ing visibility, and reject disagreements. Do not reuse `StructSizeMSL`. DDC settings add DXC revision, shader profile, and D3D12 binding-schema version; bump the shader master version for the new artifact family. Root signatures are generated at module/pipeline creation from this sidecar rather than cooked separately.

### D5. Stage register spaces map to cached root signatures and descriptor tables

Use the established stage separation: vertex `space0`, fragment `space1`, compute `space0`. Preserve independent HLSL `b`, `t`, `u`, and `s` register namespaces and reflected array counts.

A root-layout cache builds signatures from merged sidecars:

- Per-stage globals are root CBVs into aligned upload-arena ranges.
- Other CBV/SRV/UAV resources use stage-visible descriptor tables; samplers use separate sampler tables.
- The indirect visible-record ID is one dedicated 32-bit root constant.
- Compute uses the same layout rules with all-stage visibility.

Keep immutable CPU descriptors with resources/views and cache them by view description. Allocate shader-visible descriptor-table ranges from bounded frame arenas, copy the current descriptors at flush, and retain heap pages until fence completion. Cache keys include root layout, view/resource identity, sampler, and dynamic-range semantics. Required empty sampled slots bind typed fallback resources.

This bindful design fits the current RHI and avoids a bindless shader rewrite. Cook estimates root DWORD and descriptor usage; runtime repeats validation before creating a signature.

### D6. Dynamic data uses arenas; native PSOs remain lazy and fully keyed

Retain per-stage CPU constant shadows and seed them from sidecar defaults. Each draw/dispatch receives a unique 256-byte-aligned CBV range. Dynamic vertex/index/storage updates similarly use unique stream ranges or replacement allocations with completion-based retirement; no later write may alias an earlier recorded draw.

Create graphics PSOs lazily. Keys include shader/orientation variant, root layout, vertex semantics/formats/strides/input rates, topology type, raster/fill/cull/winding, per-attachment blend/color writes, depth/stencil/bias, sample state, and color/depth formats. Compute PSOs key on module and root layout. Map final DXIL `TEXCOORD<n>` semantics to RHI vertex locations and validate VS-to-PS signatures during the spike.

### D7. Three swapchain buffers and fence-bound frame contexts own lifetime

Use a flip-model DXGI swapchain with three buffers, one direct command queue, per-frame command allocators, and a monotonically increasing fence. BeginFrame waits only when the in-flight budget is exhausted, resets a completed frame context, retires completed native objects, and recycles arena/descriptor pages.

Retirement covers textures/buffers/views, converted indirect buffers, command signatures, PSOs referenced by submitted work, UI descriptors, readback allocations, and `RetainResourceForFrame` clients. Command allocators and mapped ranges cannot reset until their fence value completes.

Readback, swapchain resize, and shutdown perform explicit required drains; ordinary Present does not call queue-idle. Resize releases CPU backbuffer references only after dependent GPU work completes. Device removal records DRED information when available and fails the active run.

### D8. Explicit subresource state tracking backs all resource operations

Track D3D12 resource states per subresource and batch transitions at pass/copy/dispatch boundaries. Cover render-target/depth write, sampled reads, UAV read/write, copy source/destination, indirect argument, vertex/index, readback, and present. Insert UAV barriers for RHI storage hazards and conversion/execution ordering; do not rely on shared-renderer API calls or implicit promotion for correctness.

Implement combined native usage for mesh buffers read as storage and consumed as vertex/index/indirect data. Upload default-heap resources through retained upload allocations with `D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT` and placed-footprint row handling. Implement all current views, layered targets, comparison/border samplers, KTX2 level order, and RGB expansion.

D3D12 has no general filtering blit/mip call. Use backend-owned graphics mip generation for required renderable texture types and explicit copy operations for same-format blits. Readbacks unpitch rows, convert BGRA where needed, and return the established bottom-up RGBA8 or exact buffer bytes after a fence.

### D9. Offscreen Y handling uses cooked variants, not optional inverted viewports

Report `NdcDepthZeroToOne=true` and `ClipSpaceYDown=false`. Use ordinary positive D3D12 viewports and the cooked offscreen vertex variant that negates final clip-space Y after the ordinary vertex function. Invert winding for affected offscreen PSOs and make scissor/readback conversions target-aware. Backbuffer pipelines use the normal variant.

Inverted viewport height is capability-dependent in D3D12, so it is not the portable baseline. A single HLSL lowering option or wrapper produces the variant; runtime does no shader text patching. Mesh and fullscreen probes are both mandatory.

Select swapchain and RTV view formats that preserve the existing final-pass sRGB behavior and linear UI composition. Validate separate sRGB/UNORM RTV usage in the spike; any required conversion remains in the D3D12 render path rather than falling back to OpenGL.

### D10. Indirect preparation converts canonical arguments to root-constant records

D3D12 preparation runs a backend-owned compute kernel over canonical 20-byte `RHIIndirectDrawArgs`. Each native 24-byte record contains a visible-record root constant followed by indexed-draw arguments. The kernel transfers canonical `firstInstance` into the constant and neutralizes the native draw's start-instance field.

An `ExecuteIndirect` command signature contains one root constant followed by `DRAW_INDEXED`, plus the matching root signature. Count storage feeds the native count-buffer operand directly. Preparation inserts compute-write to indirect-argument transitions and retains both canonical and converted allocations.

The public capability values remain semantic, following Metal's native-encoding precedent: after probes pass, report multi-draw, GPU count, neutral first-instance/per-draw identity, and native batch encoding with `IndirectArgumentStride=20`. The internal 24-byte stride never escapes the backend. The existing cluster gates can use these validated semantics without a new shared RHI API.

A direct SM6.8 `SV_StartInstanceLocation` path is not required and may be considered later only as an optimization. It is not a fallback for a failed root-constant probe.

### D11. Visibility is removed

D3D12 visibility-specific code, shader permutations, artifacts, probes, and acceptance are removed from this change. No D3D12 visibility capability allowlist, renderer activation, packaged acceptance path, or native visibility performance gate is introduced. Indirect cluster GBuffer and whole-mesh rendering remain the supported GPU-driven paths. Other backends' existing visibility behavior is unchanged.

### D12. Native UI and startup paths are explicit D3D12 consumers

Adapt the upstream D3D12 ImGui renderer behind the existing `RHIDevice` UI hooks. Backend-owned SRV descriptors become texture IDs, font warmup creates native objects before render-thread handoff, and descriptor retirement follows frame fences. Initialization failure is fatal for D3D12 editor UI setup rather than permission to enter the OpenGL renderer.

RmlUi reuses the Vulkan-style packed storage-vertex path, including byte-color decoding and the required color conversion, because D3D12 supports the same SSBO contract. No GL VAO/helper is shared.

Add embedded signed DXIL and reflection for the startup probe and execute the full texture/pipeline/draw/present/readback path. A clear-only probe or accidental GLSL branch is not acceptance. Backend/device/surface/probe failure retains the existing logged OpenGL recreation path.

### D13. Cook and pak include every selectable native variant

Extend target parsing, artifact extension branches, cache loading, cook discovery, and reports together so D3D12 cannot fall through to Metal or SPIR-V handling. Include runtime-created postprocess/sky/terrain/particle/UI shaders, normal/offscreen products, and the indirect conversion kernel. Visibility artifacts are not a required package or acceptance target.

The conversion kernel is a versioned backend resource loaded from DDC/pak like Metal's native encoder resource. Its source/compiler/schema identity joins the relevant cache key. Development shader edits recook through DDC; packaged missing artifacts fail with a cook/package hint and never trigger compilation.

### D14. Acceptance is staged by semantic evidence

- G1: D1 shader, binding, orientation, and indirect probes pass with D3D12 validation.
- G2: the full D3D12 permutation matrix compiles; negative reflection/layout tests pass; cold/warm DDC and isolated pak checks pass with zero compiler invocations.
- G3: startup, resources, readbacks, resize, native UI, and HDR-off/on runtime/editor baselines pass through SFML and SDL with render threading on and off.
- G4: clustered lighting, GPU cluster, indirect-count/chunking, per-draw identity, and indirect GBuffer paths pass readback, image, capture, and packaged-run checks.
- G5: existing backend regressions, repeated startup/shutdown, representative ASAN runs, leak/live-resource checks, and startup/frame-time measurements are clean or explicitly documented.

D3D12 image baselines are independent. Tests assert the active backend so an OpenGL fallback cannot masquerade as success. PIX or an equivalent native capture must show actual indirect conversion and execution; WARP results are supplemental only.

### D15. Instance streams reuse exact-content buffers; validation is opt-in

`InstancedMeshStreamer` reuses an RHI buffer when the source address and exact matrix bytes match, allowing all passes and cube faces to share one upload. Changed contents take the existing unique-replacement update path, and entries unused for four frames are pruned. Frame-lifetime retention still protects previously recorded draws.

Production runs do not enable the D3D12/DXGI debug layer or forced DRED by default because their per-draw cost dominates dense shadow workloads. `FURY_D3D12_DEBUG_LAYER=1` enables those diagnostics explicitly and is required for validation acceptance evidence. Device-removed reporting remains active independently.

## Risks / Trade-offs

- [SPIRV-Cross HLSL changes resource names or semantics] -> Reflect final DXIL, validate sampler pairs/vertex signatures in D1, and fail cook on ambiguity.
- [MSL-sized globals corrupt D3D constant data] -> Use final DXIL layouts/defaults under a new schema and add two-stage/member-range golden tests.
- [Descriptor or upload arena reuse overwrites recorded draws] -> Unique ranges, fence-bound pages, and multi-batch/multi-frame stress tests.
- [Resource transitions are incomplete across passes] -> Per-subresource tracking, validation-as-error tests, and captures covering compute/graphics/copy/indirect chains.
- [Offscreen output is reversed on only some passes] -> Cooked variants for every vertex stage plus mesh and fullscreen probes before scene baselines.
- [Root constants diverge from canonical visible-record IDs] -> GPU conversion readback, two-command identity fixtures, and GPU-count/chunk tests independent of final images.
- [Three frames in flight increase memory and retirement complexity] -> Bound arena/heap growth, record memory high-water marks, and drain only on explicit resize/readback/shutdown paths.
- [PSO/root/descriptor churn hurts startup or frame time] -> Cache layouts/PSOs/descriptors and measure cold/warm startup and representative frame time before enabling the Windows default.
- [Native ImGui descriptors outlive their textures] -> Backend-owned IDs and fence retirement, with editor shutdown and repeated viewport/thumbnail tests.
- [DXC redistribution increases tool payload] -> Pin minimal host binaries, stage them only where compilation is supported, and exclude them from paks.

## Migration Plan

Land the dependency and D1 probes first, then production DXIL/reflection and cook/pak support, then core device/resources/commands, then runtime/editor acceptance, and finally indirect activation. Keep `FURY_RHI_D3D12` opt-in during bring-up and all advanced capabilities false until their probes pass.

Each phase keeps OpenGL/Vulkan/Metal/WebGPU and existing sidecar readers green. Existing shader artifacts remain readable; the master-version bump recooks shaders without invalidating textures. At any point, `--rhi=opengl`, `--rhi=vulkan`, or cooking without `d3d12` rolls back usage without removing other backend artifacts.

Enable the Windows compiled-in default only after G5. A failed D3D12 startup still uses the existing logged OpenGL fallback.

## Open Questions

- Exact DXC release and repository distribution layout; resolve during D1 based on SM6.0 validation/signing support and record the pin in build documentation.
