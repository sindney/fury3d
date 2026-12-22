# add-webgpu-rhi - design

## Context

The engine already has the required mid-level RHI seam: resource/device operations in `engine/Fury/RHI/RHIDevice.h`, draw/pass state in `RHICommandList.h`, and capability/convention flags in `RHITypes.h`. Vulkan is implemented, not a stub; Metal is the most complete visual reference. Existing loose GLSL uniforms become reflected per-stage globals UBOs, so no push-constant translation is needed. Cook/DDC/pak already ships SPIR-V/MSL plus reflection without a runtime compiler.

Three constraints define this design:

1. The pinned Slang package exposes WGSL, but local probes against the real shader set failed: ordinary GBuffer fragment `texture`, SH9 `inversesqrt`, and cluster layout lowering do not survive direct GLSL-to-WGSL. The working GLSL -> Slang SPIR-V path must be retained and followed by Tint.
2. Current sidecars do not contain all sampled texture/sampler bindings, and their globals sizing uses MSL rules (`engine/Fury/ShaderCompiler.cpp:334-394`, `ShaderCache.cpp:166-227`). WebGPU has no runtime shader-reflection API, so target-correct WGSL reflection is mandatory.
3. Metal uses negative-height offscreen viewports to preserve GL sampling orientation. WebGPU forbids that trick. General clamp-to-border samplers are also absent, while the shadow path depends on white-border behavior.

This change depends on `add-window-platform-abstraction` for native surface handles and lazy non-GL startup. It targets native `fury`, not the editor or browser.

## Goals / Non-Goals

**Goals:**

- Native Dawn WebGPU backend on Windows/macOS with SFML and SDL surface support.
- Host-cooked WGSL and complete versioned binding reflection in DDC/pak.
- Correct dynamic uniform/resource updates, offscreen/backbuffer orientation, shadows, readbacks, and resource retirement.
- Basic whole-mesh deferred rendering with divisor instancing and HDR off/on, including the content declared by the maintained feature-showcase scenarios and RmlUi.
- Explicit non-compute/whole-mesh fallbacks and no advanced GPU-driven capabilities.

**Non-Goals:**

- Browser/Emscripten, editor or runtime ImGui rendering, compute/SSBO lighting, GPU clusters, indirect draws/counts, visibility buffers, 64-bit atomics, geometry/mesh/ray-tracing shaders, or wireframe debug parity.
- Direct Slang GLSL-to-WGSL as the production path, runtime shader compilation in packaged games, or advanced texture/mobile targets.

## Decisions

### D1. A technical spike gates full backend implementation

Before growing the RHI, prove on one native host:

- Dawn device/surface, triangle, offscreen target, and readback with validation.
- GBuffer, SH9, and one final HDR/LDR shader through existing GLSL -> SPIR-V -> Tint.
- Collision-free globals/texture/sampler bindings serialized to reflection.
- Two consecutive draws with different uniforms using distinct ring ranges.
- Offscreen/backbuffer Y handling and white-border shadow sampling.

If Tint cannot consume the existing SPIR-V or the binding remap cannot be made deterministic, stop full backend work and reassess the shader route behind `IShaderCompiler`. Do not substitute a large source-shader rewrite implicitly.

### D2. Pin Dawn and Tint together behind a small C-API compatibility layer

Vendor a pinned Dawn revision with its matching Tint. Build only required native backends, the monolithic Dawn library, and host Tint components; disable samples/tests/unused integrations. Stage the native Dawn runtime beside `fury` as with other native dynamic dependencies. `FURY_RHI_WEBGPU` controls runtime backend sources; host Tint may be enabled for cook independently.

Use `webgpu.h` C types inside `RHI/WebGPU/WgpuCompat.*` to isolate callback/enum API differences and later Emscripten differences. Dawn/Tint versions and binding-schema version join the shader DDC key. No Dawn type escapes the backend.

A wgpu-native alternative would offer prebuilts but would not match the later `emdawnwebgpu` implementation as closely; Dawn is chosen for one native/browser backend and matching Tint.

### D3. WGSL uses the existing SPIR-V front end plus Tint

`IShaderCompiler` keeps the current assembled GLSL stage -> Slang SPIR-V step, including matrix-layout correction. Tint lowers that SPIR-V to WGSL during host cook. Add `ShaderTarget::WebGPU`, `.vert.wgsl`/`.frag.wgsl` artifacts and an offscreen vertex variant, explicit parse/extension branches, and a DDC master-version bump.

Direct Slang WGSL remains experimental and failed real probes, so it is not a fallback. The pluggable compiler boundary permits another SPIR-V-to-WGSL implementation if the D1 gate fails.

Cook discovery filters compute, clustered-lighting, GPU cluster, indirect, and visibility permutations for WebGPU. Reports list exclusions; a required basic shader failure remains fatal. Packaged runtime never links Slang/Tint.

### D4. The WGSL sidecar is the binding source of truth

Start with stage-separated groups already used by Vulkan: group 0 for vertex resources and group 1 for fragment resources. A binding allocator reserves each stage globals UBO, then assigns unique binding numbers to each separated texture and sampler. Compute/SSBO layouts are outside this target. The allocator runs before/through Tint with a validated remap, not by hoping Tint chooses usable bindings.

After WGSL generation, use Tint's reflection/inspector data to record actual group/binding, stage visibility, resource type, texture dimension/array/cube/comparison properties, sampler pairing, vertex locations, globals member offsets/default bytes, and target-correct buffer/min-binding sizes. Reject collisions and guaranteed-limit violations during cook.

The existing MSL struct-size value is not reused for WGSL. Schema versioning lets Metal/Vulkan retain their current layouts. Runtime bind-group layouts and bind groups are cached from this sidecar plus resource identities/views/samplers/dynamic-offset semantics.

### D5. Dynamic data uses per-frame arenas, never repeated writes to one shared range

Keep per-stage CPU constant shadows and name-based writes. At flush, allocate a unique range from a frame uniform arena aligned to `minUniformBufferOffsetAlignment` (at least the device requirement), queue one write for that range, and use dynamic-offset bind groups or bind groups containing the selected range. Earlier draws never reference a later write's range.

RmlUi and other dynamic vertex/index clients use unique stream-arena ranges or freshly orphaned allocations with completion-based retention. Queue writes are ordered before submission, but correctness comes from distinct ranges rather than relying on encoder ordering. Arena pages and bind groups remain alive until queue completion.

### D6. The graphics backend follows Metal's lazy-PSO model with a fuller key

Implement `WebGPUDevice`, `WebGPUCommandList`, resources, enum maps, shader modules, and native surface bridge under `engine/Fury/RHI/WebGPU/`. Lazy pipeline creation keys include module/entry variant, vertex layout, topology, raster/cull/winding, blend state per attachment, depth/stencil, depth bias, color formats, and offscreen/backbuffer orientation. Depth bias belongs in the key because WebGPU makes it pipeline state.

Wireframe, geometry shaders, native indirect encoding, renderer storage buffers, and compute entry points return unsupported while their capabilities are false. The startup probe gets embedded WGSL instead of falling through to GLSL.

### D7. Offscreen Y flip is a shader/pipeline convention, not a negative viewport

WebGPU offscreen targets use a cooked vertex-entry variant that negates final clip-space Y after the ordinary vertex function. Backbuffer pipelines use the unflipped entry. Offscreen PSOs invert winding to compensate, and scissor/readback conversions are target-aware. Fullscreen passes use the same variant so UV sampling matches the existing GL-oriented offscreen contract.

Cook emits both entries from the same WGSL/reflection and the PSO key selects one; there is no runtime string patch. D1 includes a mesh plus fullscreen textured quad probe because flipping only mesh shaders would leave postprocessing reversed.

`NdcDepthZeroToOne=true` uses the existing camera and shadow projection path. Backbuffer presentation is non-sRGB initially, preserving the existing final-pass gamma decision.

### D8. White-border shadow behavior moves into explicit sampling logic

Map clamp-to-border to clamp-to-edge only inside a shadow path that first handles out-of-range UVs. Add a small shared GLSL shadow-sample helper that returns the lit comparison when projected UV is outside the valid footprint, then performs the ordinary comparison sample otherwise. Tint and existing compilers can lower it; GL/Metal behavior is checked for parity.

This avoids smearing edge depth on WebGPU and avoids enlarging every shadow array/cube with a synthetic texel border. Any border mode not covered by a validated helper is rejected rather than silently approximated.

### D9. Implement only the basic resource/format set, but implement it completely

Initial formats include RGBA8/sRGB, RGBA16F, depth (widened to Depth32Float where appropriate), and queried BC1/3/5/7 upload. Support the 2D/array/cube/3D views used by the acceptance content, expand three-channel source data to RGBA, honor KTX mip order, and handle 256-byte texture staging row alignment.

WebGPU has no direct mipmap generation call. A backend-owned graphics mip chain pipeline generates each level/slice with the correct filtering and usage flags, including jobs submitted between frames. Readbacks use staging buffers and native Dawn event waits, preserving RHI channel/row conventions without waiting in normal frames.

Pass boundaries express producer/consumer ordering; WebGPU does not need Vulkan-style manual barriers for this basic path. Resources, surface textures, arenas, PSOs, and readbacks are retained until actual queue completion.

### D10. Basic rendering uses existing fallback branches

Publish `SupportsCompute=false`, `SupportsSSBO=false`, no indirect/cluster/visibility features, and no native batch encoding. Existing code then selects ordinary deferred lighting and divisor-based instancing. Enabling unsupported scene settings logs a reason but does not remove geometry or attempt to cook advanced permutations.

`GameUIRenderer` gains a WGSL path and binds an ordinary RHI vertex layout; the shared GL VAO helper is GL-only and cannot leak into WebGPU. Native editor selection rejects WebGPU. In GUI-enabled `fury`, the developer ImGui overlay is explicitly skipped unless a WebGPU UI renderer exists; it must never fall through to OpenGL drawing. RmlUi remains supported.

### D11. Acceptance is staged by correctness, not by a single final screenshot

- G1: D1 spike green.
- G2: all basic WGSL permutations and rich reflection compile; cold DDC and isolated pak load without a compiler.
- G3: device/resource/readback/Y/border probes clean under Dawn validation, with both window backends.
- G4: maintained `feature_hdr_off` and `feature_hdr_on` scenarios pass semantic and WebGPU-baseline image checks, inline and render-threaded.
- G5: advanced settings take documented fallbacks, native startup/shutdown soaks and representative ASAN runs are clean, and startup/frame-time evidence is recorded.

Native WebGPU baselines are independent. The existing baseline runner's actual-backend check prevents an OpenGL fallback from being mistaken for success.

## Risks / Trade-offs

- [Tint rejects existing SPIR-V or remapped bindings] -> D1 stop gate; keep the compiler pluggable and do not scale backend work before representative shaders pass.
- [Reflection lacks a binding or uses MSL sizes] -> Generate target-correct sidecars, validate against Tint reflection, and fail cook on collisions/range errors.
- [Queue writes make earlier draws read final values] -> Unique aligned ranges/orphaned allocations plus completion retention and a two-draw regression test.
- [Offscreen image is vertically reversed] -> Cooked offscreen vertex variant, winding/scissor/readback rules, and mesh/fullscreen probes before scene parity.
- [Clamp-to-edge creates dark borders] -> Explicit lit-outside shadow helper and CSM/spot footprint tests.
- [Dawn build size/API drift increases maintenance] -> Pin one revision, build minimal components, isolate the C API, and include its version in DDC keys.
- [Bind-group/PSO churn hurts startup/frame time] -> Cache layouts/PSOs/bind groups and measure cold/warm startup and representative frame time.
- [Basic fallback silently disables a requested feature] -> Log capability reasons and test that whole-mesh content remains visible; no advanced artifact is claimed as supported.
- [GUI fallback invokes GL without a GL context] -> Explicitly skip ImGui on WebGPU and keep the native editor unsupported.

## Migration Plan

Land dependency/shader spike first, then WGSL cook/reflection, then device/resources, then basic scene acceptance. Keep `FURY_RHI_WEBGPU` opt-in during bring-up and native default OpenGL unchanged. Each phase leaves existing backends and pak readers green. A WebGPU runtime/package failure can be rolled back with `--rhi=opengl` or by cooking without `webgpu`; no existing shader artifact is removed.

Browser work begins only after G4/G5. Browser async startup/readback is deliberately not contorted into the native synchronous implementation.

## Open Questions

- Exact Dawn revision/distribution and minimal native backend set; resolve during D1 dependency bring-up and record configure/staging commands.
- Whether Tint's binding remapper is sufficient directly or a small SPIR-V decoration pass is required; decide from D1 reflection evidence behind the same compiler interface.
- Whether native BC packages are worthwhile alongside the later uncompressed web baseline; query actual adapters and keep package profiles explicit rather than assuming support.
