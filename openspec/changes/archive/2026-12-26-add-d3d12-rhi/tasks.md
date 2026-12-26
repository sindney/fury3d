# Tasks

Prerequisite: stop at task 1.9 if the core HLSL/DXIL, binding, orientation, or indirect approach is not viable. Do not begin full backend implementation or enable advanced capability allowlists behind an unproven probe.

## 1. Dependencies and native technical spike

- [x] 1.1 Record native OpenGL/Vulkan basic and cluster baselines plus Windows SDK, hardware shader-model, Int64, and descriptor-heap atomic support in `docs/D3D12.md`; verify the report identifies the actual adapter and feature-query results
- [x] 1.2 Vendor a pinned DXC distribution with independent `FURY_WITH_DXC` staging and enable SPIRV-Cross HLSL; verify a host tool compiles, validates, and signs a minimal SM6.0 shader without creating a GPU device
- [x] 1.3 Build the GLSL -> Slang SPIR-V -> HLSL -> DXIL spike for representative GBuffer, SH9, shadow, UI, compute/SSBO, and postprocess stages; verify final DXIL reflection matches matrices, defaults, resources, and vertex semantics
- [x] 1.4 Build a minimal D3D12 device/HWND swapchain probe with triangle, offscreen target, readback, resize, and debug validation; verify equivalent clean runs through SFML and SDL on a hardware adapter
- [x] 1.5 Prototype root signatures, descriptor tables, fallback resources, and aligned CBV arenas; verify two draws retain different uniforms, a material change updates descriptors, and arrays/cube/shadow bindings read back correctly
- [x] 1.6 Prototype normal/offscreen DXIL variants, winding/scissor rules, and sRGB/UNORM render-target views; verify mesh, fullscreen, and UI readbacks have correct orientation and color conversion
- [x] 1.7 Prototype canonical-argument conversion and `ExecuteIndirect` with a root constant and GPU count; verify converted records, exactly N draws, two distinct visible-record IDs, and conversion-before-execution ordering
- [x] 1.9 Record the G1 evidence and any shader portability changes in `docs/D3D12.md`; verify every core probe passes with validation and no full RHI task has started after a failed core gate

## 2. Production DXIL compiler and reflection

- [x] 2.1 Add `ShaderTarget::D3D12`, target parsing/names, DXIL/offscreen artifact extensions, and explicit cache branches; verify unit tests cover every target and D3D12 never falls through to Metal or SPIR-V handling
- [x] 2.2 Integrate SPIRV-Cross HLSL lowering behind `IShaderCompiler` with stage register-space rewriting and explicit SM6.0 profiles; verify representative golden HLSL/DXIL preserves matrices, texture units, SSBO names, and numeric bindings
- [x] 2.3 Implement DXC compilation, validation, signing, diagnostics, and explicit SM6.0 profiles; verify valid signed binaries load in the native probe and invalid HLSL/DXIL returns shader/stage/profile context
- [x] 2.4 Emit the versioned D3D12 sidecar from final DXIL with resources, registers/spaces/counts, stage visibility, sampler pairs, storage identity, feature flags, and vertex semantics; verify automated comparison against independent final-binary reflection
- [x] 2.5 Serialize final CBV sizes/member layouts and source defaults, then reject invalid ranges, unexpected blocks, register collisions, unsupported resources, and root/descriptor overflow; verify positive and negative compiler fixtures pass
- [x] 2.6 Emit normal/offscreen vertex products and the dedicated indirect root-constant contract without runtime text patching; verify compiler tests inspect both vertex binaries and the reflected root parameter
- [x] 2.7 Extend `furye-cli shaderc --all --rhi=d3d12` reports for core, orientation, feature-profile, and fallback artifacts; verify the complete native permutation matrix compiles or exits nonzero with every failure named
- [x] 2.8 Document the DXIL route, sidecar schema, register-space mapping, and profile policy in `docs/D3D12.md`; verify the documented shaderc and diagnostic-artifact commands run as written

## 3. DDC, cook, CLI, and packaged shaders

- [x] 3.1 Add DXC/profile/binding-schema identities to D3D12 DDC settings and bump the shader master version; verify cold/warm DDC behavior, targeted invalidation, and unchanged texture cache hits
- [x] 3.2 Implement development and packaged DXIL/reflection loading in `ShaderCache`/`Shader::Compile`; verify editor source edits recook and packaged missing artifacts fail with an actionable cook/package hint
- [x] 3.3 Extend cook discovery and manifests for all basic, runtime-created, compute, cluster, indirect, offscreen, profile, and fallback artifacts; verify D3D12-only cook reports exact expected counts and roles
- [x] 3.4 Add the versioned D3D12 indirect-conversion kernel as a backend resource in DDC/cook/pak; verify an isolated native load initializes conversion without HLSL source or DXC
- [x] 3.5 Add `d3d12` to cook/package/shaderc argument validation, help, defaults, and reports; verify valid, restricted, mixed-target, compiled-out, and unknown-target CLI cases
- [x] 3.6 Extend `tests/pak_pipeline.sh` or its native equivalent for D3D12; verify an isolated pak boots with source shaders, host DDC, Slang, SPIRV-Cross, and DXC unavailable and every shader resolves from the pak
- [x] 3.7 Document D3D12 cook/package/cache behavior and compiler exclusions in `docs/CLI.md` and `docs/D3D12.md`; verify the documented cold cook, recook, restricted package, and isolated-package commands

## 4. Backend registration, device, swapchain, and lifetimes

- [x] 4.1 Add the D3D12 enum/factory/build option and Windows runtime/editor support matrices; verify selection queries, settings lists, compiled-out rejection, non-Windows rejection, and unchanged OpenGL defaults
- [x] 4.2 Implement adapter/device creation, feature/limit queries, debug/DXGI diagnostics, object names, and DRED/device-removed reporting; verify a deliberate validation error fails with context and basic capabilities match queried support
- [x] 4.3 Implement flip-model three-buffer HWND swapchains and sRGB/UNORM RTV selection through native window descriptors; verify equivalent SFML/SDL frames and no window-library calls in shared rendering
- [x] 4.4 Implement direct-queue submission, per-frame allocators, fence-bound BeginFrame/EndFrame/Present, and bounded in-flight contexts; verify multi-frame tests show no ordinary queue-idle wait or allocator reset before completion
- [x] 4.5 Implement fence retirement for native resources, views, heaps, arenas, readbacks, PSOs, UI objects, and `RetainResourceForFrame`; verify streaming/destruction stress retains every submitted reference and recycles only completed pages
- [x] 4.6 Implement safe swapchain resize, explicit readback/resize/shutdown drains, and device-removed failure propagation; verify repeated resize/startup/shutdown tests report no live objects or stale backbuffer use
- [x] 4.7 Document backend build flags, selection/fallback, frame pacing, and retirement rules in `docs/D3D12.md`; verify the documented Windows configure/build commands produce `fury`, `furye`, and `furye-cli`

## 5. Resources, transitions, mip generation, and readbacks

- [x] 5.1 Implement enum maps and vertex/index/uniform/storage/indirect buffers with combined usage and safe static/dynamic updates; verify GPU tests cover partial updates, 16/32-bit indices, storage-plus-mesh usage, and retirement
- [x] 5.2 Implement textures, RGB expansion, compressed KTX2 uploads, 2D/cube/array/3D views, and comparison/border samplers; verify every level/layer, mip order, format, and sampled output under D3D12 validation
- [x] 5.3 Implement render-target sets with MRT/depth, mip/layer/cube-face/3D-slice attachments, clear/load/store behavior, and cached views; verify focused layered-target and reattachment readbacks
- [x] 5.4 Implement placed-footprint uploads and per-subresource render/sample/UAV/copy/indirect/present transitions plus UAV barriers; verify validation-clean captures of render-to-sample, compute-to-draw, copy, and readback chains
- [x] 5.5 Implement backend-owned graphics mip generation and required copies/blits; verify sampled mip goldens for all supported runtime-generated texture types and between-frame jobs
- [x] 5.6 Implement synchronous texture/backbuffer/buffer readbacks with fence completion, row unpitching, BGRA/RGBA conversion, and exact ranges; verify odd-width images, bottom-up rows, offset/size counters, and failure cases
- [x] 5.7 Document resource-state, footprint, mip, and readback conventions in `docs/D3D12.md`; verify named resources and states are visible in a representative native capture

## 6. Root signatures, descriptors, PSOs, and command recording

- [x] 6.1 Implement DXIL shader modules and root-layout/signature caches from merged sidecars; verify stage visibility, root DWORD limits, root constants, and graphics-stage merge tests
- [x] 6.2 Implement immutable CPU views, bounded shader-visible descriptor/sampler arenas, and typed fallback resources; verify material/view changes, empty slots, heap exhaustion/recycling, and no stale descriptor reuse
- [x] 6.3 Implement reflected CPU constant shadows/default seeding and unique 256-byte-aligned CBV ranges; verify two-draw, multi-frame, stage-independent, default, and optimized-out-uniform tests
- [x] 6.4 Implement lazy graphics/compute PSO caches with complete state and final input semantics; verify static, skinned, divisor-instanced, constant-fill, dynamic-module, and state-key isolation tests
- [x] 6.5 Implement render-target/pass recording, viewport/scissor/clears, vertex/index binding, direct/indexed/instanced draws, and mid-pass state; verify each draw observes its recorded state and attachments
- [x] 6.6 Implement dynamic stream arenas, dispatch, RHI barriers, copies, and blits in the command list; verify multi-batch UI/particle data and compute/copy consumers never observe later writes or stale contents
- [x] 6.7 Integrate [0,1] depth, normal/offscreen variant selection, winding/scissor conversion, depth bias, and backbuffer color behavior; verify PreZ, `gl_FragDepth`, shadow, mesh, and fullscreen goldens
- [x] 6.8 Integrate `TrackRenderTarget` and GPU-dump discovery with D3D12 readbacks; verify runtime-created targets appear in dumps with correct rows/channels and no native API leaks into shared code
- [x] 6.9 Document root/descriptor/PSO keys, arena rules, and coordinate conventions in `docs/D3D12.md`; verify the documented two-draw and orientation probes produce the stated results

## 7. Startup, native UI, and basic runtime/editor acceptance

- [x] 7.1 Add embedded signed DXIL/reflection to the startup texture/pipeline/draw/present/readback probe; verify forced device/surface/shader/probe failures log the step and recreate OpenGL, while successful runs report active `d3d12`
- [x] 7.2 Adapt native ImGui D3D12 initialization, font warmup, drawing, texture descriptors, and shutdown behind RHI UI hooks; verify editor fonts/images/multiple batches render with no OpenGL fallback and clean descriptor retirement
- [x] 7.3 Add the D3D12 RmlUi packed storage-vertex path with byte-color decoding and color conversion; verify dynamic geometry, several textures, and UI image/color baselines
- [x] 7.4 Run SH9 and probe-volume GPU goldens on D3D12; verify semantic values and images match the established tolerances with validation enabled
- [x] 7.5 Verify D3D12 editor picking, screenshots, thumbnails, and scene UI through RHI readbacks; verify automation succeeds without an OpenGL device and repeated captures do not leak descriptors
- [x] 7.6 Add and approve the native D3D12 `feature_hdr_off` baseline; verify required scene/UI content through SFML and SDL with render threading on and off and an explicit active-backend assertion
- [x] 7.7 Add and approve the native D3D12 `feature_hdr_on` baseline; verify exposure, tone mapping, color conversion, shadows, transparency/particles, and RmlUi composition
- [x] 7.8 Document runtime/editor UI support, startup probing, fallback, and baseline commands in `docs/D3D12.md`; verify the documented editor and two runtime acceptance commands

## 8. Compute, clustered lighting, and indexed indirect rendering

- [x] 8.1 Enable D3D12 compute/SSBO capabilities only after dispatch, range, and storage-barrier probes pass; verify unsupported/failed probes leave capabilities false and whole-mesh fallbacks intact
- [x] 8.2 Integrate clustered deferred lighting and instance/cluster compute passes; verify CPU/GPU selected sets, light assignment, readbacks, and final images against the native reference
- [x] 8.3 Implement production indirect-batch conversion with canonical input, 24-byte native records, usage/state transitions, and retained allocations; verify converted record contents and count/offset/capacity validation by readback
- [x] 8.4 Implement the root-constant shader variant, command signatures, and per-draw identity binding; verify two-command and mixed-batch fixtures select distinct visible records with no start-instance dependency
- [x] 8.5 Implement `ExecuteIndirect` GPU counts, bounded chunking, batch bindings, and semantic capabilities/statistics; verify exactly N draws, forced chunk splits, no CPU count readback, and no execution beyond N
- [x] 8.6 Enable D3D12 GPU cluster activation through the validated capabilities; verify tank selected sets, GBuffer/final images, draw/triangle statistics, deterministic overflow fallback, and debug views
- [x] 8.7 Capture native cluster conversion/execution under validation and stress in-flight batch retention; verify ordering, live resources, mixed passes, resize, and repeated shutdown in the capture/readback report
- [x] 8.8 Document canonical/native indirect layouts, capability semantics, count rules, and fallback behavior in `docs/D3D12.md`; verify the documented indirect smoke and capture commands

## 10. Cross-backend hardening and final gate

- [x] 10.1 Run existing OpenGL/Vulkan/Metal/WebGPU regressions and shared shader/cook/pak suites; verify no selection, artifact-reader, image, or CLI regression and record platform-specific tests not runnable on Windows
- [x] 10.2 Run D3D12 startup/resize/shutdown soaks, render-thread on/off lanes, and representative AddressSanitizer builds; verify engine-owned lifetime/race/leak findings are fixed or third-party limitations are explicitly recorded
- [x] 10.3 Measure cold/warm shader/PSO startup, root/descriptor cache behavior, frame time, arena/heap high-water marks, and pak sizes; verify results are recorded and no unbounded growth appears in the soak
- [x] 10.4 Update architecture, build, CLI, cook/package, and troubleshooting documentation with final D3D12 pins and commands; verify a clean Windows configure/build and the documented native smoke workflow from the updated instructions
- [x] 10.5 Complete USER native visual review of runtime/editor basic and available GPU-driven scenes; verify reviewed captures are recorded and any unverified adapter/feature path remains explicitly open
- [x] 10.6 Enable `FURY_RHI_D3D12` by default for native Windows after prior gates; verify a default configure builds the backend, supported lists include it, non-Windows builds exclude it, and the default active RHI remains OpenGL
- [x] 10.7 Run the final isolated pak, HDR-off/on, editor UI, indirect, fallback, validation, and native regression gates; verify the final report contains active-backend evidence, native captures/readbacks, and no unexplained skipped required test
- [x] 10.8 Remove superseded one-off D3D12 spike and mid-implementation test sources, standalone CMake runners, and ignored test artifacts; verify no build or test references remain, maintained acceptance/regression coverage stays runnable, and final evidence is retained outside the cleaned-up files
