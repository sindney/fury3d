# add-webgpu-rhi - tasks

Prerequisite: `add-window-platform-abstraction` is implemented and accepted. Stop at task 1.6 if the shader/binding/orientation approach is not viable; do not begin full RHI work behind an unproven shader path.

## 1. Dawn and shader/binding technical spike

- [x] 1.1 Confirm the window-platform gates and record native OpenGL/Metal/Vulkan basic HDR-off/on baselines plus host/toolchain availability
- [x] 1.2 Vendor a pinned Dawn+Tint revision with minimal native components, host Tint libraries, monolithic Dawn runtime staging, `FURY_RHI_WEBGPU`, and a C-API `WgpuCompat` skeleton
- [x] 1.3 Build a native Dawn device/surface triangle probe with offscreen readback, validation errors as failures, and one native window-backend surface
- [x] 1.4 Compile representative GBuffer, SH9, and final HDR/LDR shaders through existing GLSL -> Slang SPIR-V -> Tint WGSL and inspect entry points, matrix layout, defaults, and resource output
- [x] 1.5 Prototype deterministic vertex/fragment binding remapping with globals UBOs and separated texture/sampler entries, serialize the reflection, and validate it by rendering and readback
- [x] 1.6 Demonstrate two consecutive draws with different uniforms using unique aligned ring ranges, offscreen/backbuffer Y handling including a fullscreen pass, and lit-outside shadow sampling; GATE: proceed only if all probes pass

## 2. Production WGSL compiler and reflection

- [x] 2.1 Add `ShaderTarget::WebGPU`, explicit WGSL artifact extensions/parse branches, Tint+binding schema versions in DDC keys, and a shader DDC master-version bump
- [x] 2.2 Integrate SPIR-V-to-WGSL Tint lowering behind `IShaderCompiler`, retaining the existing matrix correction and reporting shader/permutation/stage diagnostics
- [x] 2.3 Implement the stage-group binding allocator and versioned WGSL sidecar with actual groups/bindings, stage visibility, resource/dimension/comparison types, sampler pairs, vertex inputs, defaults, and target-correct buffer sizes
- [x] 2.4 Emit cooked normal and offscreen-Y vertex entry variants from the same stage data and include orientation in PSO/reflection identity without runtime WGSL string patching
- [x] 2.5 Add negative compiler tests for binding collisions, invalid member ranges, unsupported resources, guaranteed-limit overflow, and missing texture/sampler metadata
- [x] 2.6 Filter compute, clustered lighting, GPU cluster, indirect, and visibility permutations from WebGPU discovery and make shaderc reports distinguish exclusions from compiled artifacts
- [x] 2.7 GATE: compile and validate every basic deferred/HDR/RmlUi/runtime-created WGSL permutation required by the acceptance scenes, with all failures named and no advanced artifact claimed

## 3. DDC, cook, and packaged shader loading

- [x] 3.1 Extend `ShaderCache` and `Shader::Compile` for WGSL/reflection loading, correct offscreen variant selection, cold/warm DDC hits, and no accidental fall-through to Metal or GLSL
- [x] 3.2 Extend cook manifest/discovery and `furye-cli cook/package --rhi=webgpu` for all basic scene, postprocess, sky/terrain/particle, and RmlUi artifacts plus documented advanced exclusions
- [x] 3.3 Implement packaged WebGPU loading that requires cooked WGSL/reflection and never invokes Slang/Tint, with clear missing-artifact errors
- [x] 3.4 Verify an isolated native WebGPU pak with source shaders and host DDC unavailable, checking every expected WGSL/reflection pak hit and zero compiler invocations

## 4. Native WebGPU device and resources

- [x] 4.1 Add the WebGPU backend enum/name/factory, native runtime support matrix, editor rejection, compiled-out handling, and `--rhi=webgpu` startup selection
- [x] 4.2 Implement native instance/adapter/device creation, required limits/feature queries, uncaptured-error/device-loss handling, and SFML+SDL surface creation through native window descriptors
- [x] 4.3 Implement BeginFrame/EndFrame/Present, surface acquisition/reconfiguration, command submission, completion tracking, and deferred retirement for native resources and arena pages
- [x] 4.4 Implement enum maps, buffers, textures, 2D/array/cube/3D views, samplers, RGB expansion, queried BC uploads, and KTX mip-order/256-byte staging-row handling
- [x] 4.5 Implement render target sets with MRT/depth, layer/cube-face/3D-slice attachment, clear/load/store behavior, and unscaled blits/copies required by the basic pipeline
- [x] 4.6 Implement backend-owned graphics mip generation for all required texture types and between-frame jobs, with validation and sampled-output tests
- [x] 4.7 Implement native texture/backbuffer/buffer readbacks through staging and Dawn completion waits, preserving RHI channels/rows and never waiting in ordinary frames

## 5. Pipelines, commands, and dynamic binding

- [x] 5.1 Implement WGSL shader modules and lazy graphics PSO caches keyed by module/entry, vertex layout, topology, raster/blend/depth/stencil, depth bias, attachment formats, and Y convention
- [x] 5.2 Implement reflected per-stage CPU constant shadows/default seeding and aligned per-frame uniform arenas with dynamic offsets or stable ranged bind groups
- [x] 5.3 Implement bind-group layout/group caches with complete texture+sampler bindings, fallback resources, correct stage visibility, and no stale material/view reuse
- [x] 5.4 Implement command-list render targets, viewport/scissor, raster/depth/blend state, vertex/index buffers, whole-mesh draws, and divisor-based instancing with pass-order synchronization
- [x] 5.5 Implement offscreen/backbuffer Y entry selection, winding/scissor/readback conversions, [0,1] camera/shadow depth, and non-sRGB backbuffer gamma behavior
- [x] 5.6 Implement dynamic vertex/index streaming for RmlUi/particles, a WGSL RmlUi path, and ordinary RHI vertex layouts with no shared GL VAO helper on WebGPU
- [x] 5.7 Add explicit lit-outside shadow sampling helpers and WebGPU clamp policy, then verify CSM/spot footprint behavior and existing-backend parity
- [x] 5.8 Add focused two-draw uniform, multi-batch dynamic UI, mip, layered-target, readback, resize, and resource-retirement tests under Dawn validation

## 6. Capability fallbacks and startup policy

- [x] 6.1 Publish no compute/SSBO, indirect, GPU cluster, visibility, native batch, or unsupported geometry/wireframe capabilities and make corresponding entry points return clear unsupported results
- [x] 6.2 Verify ordinary deferred lighting and whole-mesh/divisor fallbacks when advanced scene settings are enabled, with diagnostics and required geometry still rendered
- [x] 6.3 Disable the native runtime ImGui overlay on WebGPU unless explicitly implemented, prevent any OpenGL UI fallback, and keep RmlUi rendering available
- [x] 6.4 Add the embedded-WGSL startup texture/pipeline/clear/present/readback probe and logged native OpenGL fallback on device/surface/probe failure

## 7. Basic deferred acceptance and hardening

- [x] 7.1 Add focused WGSL golden/render tests for matrices/defaults, texture+sampler splitting, Y orientation, shadow borders, and packaged reflection
- [x] 7.2 Add and approve the native WebGPU `feature_hdr_off` baseline; pass semantic content/UI checks with render threading on and off and no Dawn validation errors
- [x] 7.3 Add and approve the native WebGPU `feature_hdr_on` baseline; pass tone mapping, exposure, color conversion, transparency/particles, and UI composition checks
- [x] 7.4 Repeat representative native WebGPU boots through SFML and SDL, including resize, surface loss/reconfiguration, forced fallback, and repeated shutdown
- [x] 7.5 Verify clustered-lighting/GPU-cluster/visibility-enabled scenes retain ordinary whole-mesh deferred output and submit no unsupported command/dispatch
- [x] 7.6 Run existing native OpenGL/Metal/Vulkan regressions and shared shader/cook/pak suites to show no existing-backend or artifact-format regressions
- [x] 7.7 Run representative native WebGPU ASAN and startup/frame soak lanes, fixing engine-owned lifetime/race/leak findings and documenting unsupported sanitizer coverage in Dawn itself
- [x] 7.8 Measure and record cold/warm shader/PSO startup, bind-group cache behavior, basic scene frame time, and pak artifact counts/sizes

## 8. Documentation and final gate

- [x] 8.1 Update architecture, CLI, cook/package, and backend documentation with Dawn/Tint pins, WGSL/reflection schema, Y/border/uniform rules, supported basic features, and explicit advanced/editor exclusions
- [x] 8.2 Complete USER native visual review on available Windows/macOS hosts and record any unverified host as open rather than claiming it from another backend
- [x] 8.3 Run the final isolated pak, HDR-off/on, fallback, validation, and native regression gates and confirm the WebGPU backend is ready for the separate Emscripten change
