# add-webgpu-rhi - implementation evidence

## 4.1-4.3 Backend selection, native context, and frames

The backend registry recognizes `webgpu`/`wgpu`, exposes it only for native runtime builds with `FURY_RHI_WEBGPU=ON`, and rejects it in editor builds. Editor project settings display a runtime-only WebGPU scene value with the selector disabled and an explanatory tooltip. `r.rhi` validation and the factory include WebGPU. OpenGL remains the default and startup fallback.

`WgpuCompat` owns native instance/adapter/device/surface handles, adapter feature/limit queries, uncaptured errors, device loss, frame encoders, backbuffer acquisition, surface reconfiguration, queue submission serials, and deferred retirement callbacks. Basic limits are required explicitly; compute/SSBO/indirect capabilities are false, NDC depth is [0,1], backbuffers are non-sRGB, and BC support is queried. Cocoa surfaces come from the existing SFML/SDL native descriptors, with CAMetalLayer ownership retained correctly.

The device smoke creates the real RHI device and runs two BeginFrame/EndFrame/Present cycles, resizing before the second cycle. Both window backends passed:

```text
FURY_WINDOW=sfml /tmp/fury-webgpu-bin/fury webgpu-device-smoke
webgpu-device-smoke: backend=webgpu format=27 uniform_alignment=256 validation_errors=0 PASS

FURY_WINDOW=sdl /tmp/fury-webgpu-bin/fury webgpu-device-smoke
webgpu-device-smoke: backend=webgpu format=27 uniform_alignment=256 validation_errors=0 PASS
```

`cmake --build build-webgpu/engine --target fury furye-cli -j 8` exits 0 with the host WGSL compiler linked only into `furye-cli`. The runtime loads the staged Dawn dylib; Tint headers compile as C++20 only in `WgslCompiler.cpp` and use Dawn's usage-requirement target.

## 2.1-2.7 Production WGSL compiler and G2 gate

`ShaderTarget::WebGPU` and `.vert.wgsl`/`.frag.wgsl` artifacts use DDC master version 4. WebGPU keys include the Dawn/Tint revision and binding schema 1. The existing Slang front end retains its matrix correction and emits SPIR-V 1.3; in-process Tint performs binding remapping, WGSL generation, validation, and inspection only in the host CLI. Non-host builds report missing cooked artifacts instead of requiring Tint symbols.

Reflection schema 4 records normal/offscreen entry names, actual stage groups and bindings, visibility, resource dimensions/types, comparison metadata, sampler pairs, vertex inputs, defaults, and target-correct UBO sizes. Vertex WGSL contains a second cooked `main_offscreen` entry, reparsed and validated before storage. Metadata validation rejects collisions, invalid ranges, unsupported resources, and incomplete sampler pairs. `furye-cli shaderc --negative-tests` passes all 5 expected rejections.

Cook discovery excludes compute/SSBO, clustered lighting, indirect/GPU cluster, and visibility permutations and prints those exclusions separately from compiled counts. `furye-cli shaderc --all --rhi=webgpu` passes **118/118** basic permutations with 166 exclusions, including the runtime-created `Resource/Shader/GameUI.glsl`. The gate log is `/tmp/fury-webgpu-gate2-final.log`.

Required source portability changes include explicit LOD 0 for single-level targets in non-uniform control flow, uniform-control-flow derivatives or analytic gradients for mipmapped textures, finite-range SH9 checks, and continue/break-free loop CFGs. Existing GBuffer/SH9, ocean, cloud, postprocess, particle, and shadow behavior is retained; no derivative-uniformity suppression is used.

## 3.1-3.4 DDC, cook, and isolated pak

WebGPU runtime modules use GLSL only as a DDC lookup key. A missing artifact fails before Slang with the key and a cook/package hint; host Tint availability never changes the pinned DDC identity. Dawn compilation-info errors fail module creation. Reflection drives uniforms and attributes, and `GetVertexEntry` selects normal versus offscreen entries without source edits.

Cold WebGPU cook for `Projects/samples/fox/Fox.bin` produced 71 supported shader targets; the warm cook reported 0 cooked and 71 DDC hits. `furye-cli package ... --rhi webgpu` wrote `/tmp/fury-webgpu-fox/Fox.pak` with 142 WGSL stages and 71 reflection sidecars plus scene/resources and the documented exclusions.

The runtime smoke first passed from DDC with zero compiler invocations. It then passed from the mounted pak with an empty host DDC, reading every one of the 142 WGSL and 71 reflection artifacts. Finally, with the loose `Resource/` link hidden and an empty working directory, it still passed entirely from packaged assets:

```text
webgpu-shader-smoke: loaded=1 compiler_invocations=0 stage_artifacts=142 reflection_artifacts=71 PASS
webgpu-shader-smoke: valid=1 entry=main offscreen=main_offscreen pos=0 color=1 uv=2 viewport=1
```

## 4.4, 4.6, and 4.7 Resources, mips, and readbacks

The device now implements basic buffers, 2D/array/cube/3D textures and views, standalone samplers, RGB expansion, queried BC formats, dynamic-buffer replacement, layered render-target attachments, unscaled copies, graphics mip generation, and staging readbacks. Three-channel uploads/readbacks expand or repack correctly. Between-frame mip work uses distinct parameter buffers and pass boundaries; 3D mip depth and array layer arguments shrink correctly. BGRA backbuffers convert to RGBA. Queue waits occur only on explicit readback/shutdown paths.

`webgpu-resource-smoke` passes all of the following with zero Dawn validation errors: RGB upload/copy/readback, generated 2D/array/3D mip levels and sampled output, layered render-target view updates, and a partial dynamic-buffer update checked through buffer readback.

```text
webgpu-resource-smoke: rgb=1 mips=1 array=1 volume=1 dynamic=1 validation_errors=0 PASS
```

## 5.1-5.8 Command lists, dynamic binding, and scene verification

The command list now creates cached graphics pipelines and bind-group layouts from WGSL reflection, allocates a unique aligned uniform range per draw, binds separated textures/samplers with fallbacks, and encodes indexed/non-indexed and instanced draws. Interleaved streams retain their byte offsets, including RmlUi's 20-byte position/packed-color/UV layout. Dynamic buffer replacement records preservation and upload copies in command order, so earlier draws retain their original buffers and later draws see the new data.

Task 4.5 is covered by actual MRT/depth/layered render passes and copy/readback checks. The focused smoke uses `SetPipeline`, two indexed offscreen batches with distinct translations, a dynamic vertex update and right-half scissor, then a full backbuffer draw through explicit pipeline vertex attributes. It passes with red left/green right offscreen output, green backbuffer output, and no Dawn validation errors:

```text
webgpu-draw-smoke: offscreen=1 backbuffer=1 presented=1 instanced=1 validation_errors=0 PASS
webgpu-resource-smoke: rgb=1 mips=1 array=1 volume=1 dynamic=1 mrt=1 mrt_keep=1 color_depth=1 depth_only=1 layer=1 cube=1 slice3d=1 copy3d=1 copycube=1 copy_mismatch=1 ds24=1 validation_errors=0 PASS
```

Both smokes also pass under AddressSanitizer with no sanitizer findings. The draw smoke additionally proves two translated divisor instances into a depth-enabled MRT target. Depth textures use unfilterable texture layouts and matching non-filtering sampler variants; layout and PSO keys include the effective resource formats. Presented readback uses an owned snapshot copied before the surface is presented, so post-present screenshots are valid and bottom-up like the other backends. The draw smoke compares active-backbuffer and post-present bytes from the same frame for exact equality; normal and ASAN runs pass with zero Dawn validation errors.

The real feature scene renders static/skinned geometry, materials, CSM/spot shadows, particles, postprocessing, and multi-batch RmlUi with no Dawn diagnostics. Cook emits the runtime LDR postprocess variants and the same GameUI source variant used by `GameUIRenderer`. All four deterministic lanes pass semantic checks with `backend=webgpu`, 1280x720 output, 37 particles, and no Dawn errors:

```text
SCENARIO_SEMANTIC_OK feature_hdr_off / feature_hdr_on
SCENARIO_META name=feature_hdr_off backend=webgpu size=1280x720 hdr=false ... particles=37 (render thread off and on)
SCENARIO_META name=feature_hdr_on backend=webgpu size=1280x720 hdr=true ... particles=37 (render thread off and on)
```

The four current inline/threaded captures are `/tmp/fury-webgpu-capture-matrix/feature_hdr_{off,on}-rt{0,1}.png`. Each is pixel-identical to its approved backend baseline. Tasks 4.5 and 5.1-5.8 are complete.

## 6.1, 6.3, and 6.4 Capabilities, UI policy, and startup

Compute, SSBO, indirect, cluster/visibility, geometry-stage, and native-batch entry points report unsupported results and their capabilities remain false. Runtime ImGui initialization logs `ImGui overlay unavailable on WebGPU` and returns without creating an OpenGL context or renderer; RmlUi continues through the ordinary RHI path.

Startup uses an embedded WGSL green-triangle probe with explicit vertex geometry, no uniform buffers, backbuffer clear/draw/readback/present, and Dawn error checks. It requires no DDC or host compiler. `FURY_FORCE_NONGL_FAILURE=1` verifies the logged native OpenGL fallback, including window/context recreation and a successful frame-2 screenshot. SFML and SDL device/resize smokes both pass with zero validation errors.

## 6.2 and 7. Advanced-setting acceptance and hardening

With `FURY_CLUSTERED=1 FURY_GPU_CLUSTER=1 FURY_VISIBILITY=1`, the feature scene renders through ordinary deferred fallbacks with `clustered_effective=0`, required geometry intact, and no unsupported commands or Dawn errors. Tasks 6.2 and 7.5 are complete.

The SH9 golden, raw Y/border/uniform spike, and packaged reflection checks pass. `Resource/Shader/Probe/SH9Golden.glsl` is included in cook, and the probe uses the shared include loader so its DDC identity matches cook. Task 7.1 is complete.

Three startup/shutdown cycles per window backend, explicit surface unconfigure/reconfigure, and real SFML/SDL 1280x720 -> 960x540 captures pass. Task 7.4 is complete.

Existing-backend shaderc passes 850/850. Sequential OpenGL/Metal/Vulkan semantic and temporal lanes pass; OpenGL/Metal image differences match the previously recorded host drift (fraction > 8 approximately 0.011), and Vulkan has no approved feature baselines. All pak tests pass. `tests/streaming_pak.sh` now honors `FURY_BIN`/`FURY_CLI_BIN` and aligns `FURY_DDC` with its explicit package DDC argument. Task 7.6 is complete.

Inline and threaded 40-frame ASAN feature runs are clean, plus ten ASAN startup/shutdown cycles across SFML and SDL. Shutdown now releases replay resources, RenderUtil statics, temporary textures, and render-thread packets before RHI destruction; inline `RenderThread::Stop` also resets packets. Dawn itself is not sanitizer-instrumented. Task 7.7 is complete.

Measured on the macOS Apple M4 Pro host with 1280x720 HDR-off feature content:

| Measurement | Result |
| --- | ---: |
| Cold cook | 7.44 s: 7 textures and 124 shader targets |
| Warm cook | 0.21 s: 7 texture and 124 shader DDC hits |
| First-frame process, cold startup | 0.93 s; game 33.77 ms, render CPU 16.92 ms |
| First-frame process, warm startup | 0.33 s; game 30.85 ms, render CPU 13.54 ms |
| Frame-40 steady frame | game 8.27 ms, render CPU 7.61 ms |
| PSO cache after 40 frames | 2387 hits, 14 creates |
| Bind-layout cache after 40 frames | 10660 hits, 17 creates |
| Bind-group cache after 40 frames | 3729 hits, 1073 creates |
| Uniform arena writes after 40 frames | 3800 |

The feature pak is 5,418,305 bytes with 444 entries, including 248 WGSL stages and 124 reflection sidecars. It loads with zero compiler invocations. Task 7.8 is complete.

## 7.2 and 7.3 Approved baselines

USER approved the fresh HDR-off and HDR-on captures after same-frame active-backbuffer/post-present readback was verified byte-identical in normal and ASAN draw smokes. The approved PNGs and metadata are checked in under `tests/baselines/webgpu/`; both feature scenarios now include the WebGPU lane.

All four direct HDR-off/on, render-thread-off/on captures are pixel-identical to the approved images, with semantic checks and Dawn diagnostics clean. Checked-in baseline runner lanes also pass with zero image diff and temporal checks:

```text
feature_hdr_off: fox=4.1115 james=1.8584 campfire=1.5630 tanks=0 title=0
feature_hdr_on: fox=4.2928 james=2.2873 campfire=1.9552 tanks=0 title=0
```

Tasks 7.2 and 7.3 are complete. Task 8.1 documentation is in `docs/WEBGPU.md`, with CLI, cook/package, architecture, build-flag, and Dawn dependency updates.

## 8.3 Final gate evidence

The isolated binary directory contains no loose `Resource` or `Projects`. With an empty DDC, the feature pak loads all 248 WGSL stages and 124 reflection sidecars with zero compiler invocations and boots the scene with no Dawn errors. Final fixes request `TextureCompressionBC`, align compressed allocations and copy extents to physical block boundaries, and cover a two-mip 37x37 BC1 case in `webgpu-resource-smoke`. Normal and ASAN draw/resource smokes pass, including divisor instancing and the odd-size BC upload.

Final shader gates pass 124/124 WebGPU and 868/868 existing-backend compilations. Forced OpenGL fallback passes again with a successful frame-2 capture. Both checked-in WebGPU baseline lanes pass with zero image diff and clean temporal checks. The isolated feature pak boots from an executable directory with no loose `Resource` or `Projects`, using an empty DDC and producing no compiler invocations or Dawn errors. OpenGL/Metal retain the documented pre-existing host drift and Vulkan still lacks approved feature baselines; those existing-backend results are unchanged by the WebGPU readback regression test and baseline additions.

Task 8.2 USER native visual review and task 8.3 final macOS sign-off are complete; the backend is ready for the separate Emscripten change. Native Windows validation remains unverified on this host and is not inferred from the macOS results.

## USER visual follow-up

The first review found opaque UI word backgrounds and nearest-looking shadows. `SetTexture` now binds matching texture bindings directly, using sampler pairs and the `<name>_sampler` convention for sampler lookup, so GameUI no longer falls back to the default texture. `ShadowCommon.glsl` now performs bilinear depth reads before comparison in deferred, forward, particle, and ocean paths. Both shader gates still pass, ASAN is clean, and the repacked isolated scene boots without errors. Review candidates were regenerated at the same `/tmp/fury-webgpu-candidates/webgpu/` paths with transparent UI backgrounds and filtered shadows. Approval remains pending.

Follow-up comparison found two more state bugs: WebGPU left attachment-0 blending disabled from an earlier pass, so RmlUi became opaque despite valid atlas alpha. `SetRasterState` and `SetBlendMode` now re-enable attachments like Metal/Vulkan. Deferred CSM selection also compared projected NDC Z with negative view-space split thresholds, selecting the far cascade for every WebGPU receiver. It now uses linear view Z, matching the other shadow paths. Raw cascade bytes match OpenGL exactly, confirming the remaining issue was lookup/cascade selection rather than map resolution. WebGPU render-target tracking now includes shadow layers in the existing GPU dump.

USER confirmed the live WebGPU view and approved the fresh HDR-off/on screenshot baselines. The screenshot concern was resolved with a same-frame active/presented byte-equality regression test and fresh deterministic captures; older `/tmp/fury-webgpu-hdr-*` images predate the final visual fixes. All 47 tasks are complete. Native Windows validation remains unverified.
