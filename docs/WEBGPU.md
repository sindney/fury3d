# WebGPU backend

Native WebGPU support targets the `fury` runtime through Dawn. It implements the basic deferred renderer with HDR off and on, including static/skinned meshes, divisor instancing, direct lights and shadows, transparency, particles, postprocessing, and RmlUi. Browser/Emscripten execution is a separate change. Windows uses D3D12 through Dawn.

## Build and selection

- `FURY_RHI_WEBGPU=ON` builds the runtime backend against the prebuilt Dawn SDK. Windows also stages `dxcompiler.dll`, `dxil.dll`, and `d3dcompiler_47.dll` beside the executables, which the SDK's Dawn loads at runtime.
- `FURY_WITH_TINT=ON` builds the host shader compiler used by `furye-cli`; packaged runtimes do not invoke Slang or Tint.
- Dawn and Tint come from the pinned SDK release `v20261225.195847` (Dawn `2dbf4a96a139011949c7c57d096c4302482131f5`). Either option needs a Release build. See `engine/ThirdParty/Dawn.md` for dependency and staging details.
- Runtime selection is `--rhi=webgpu` or `FURY_RHI=webgpu`. Windows supports `opengl,vulkan,webgpu`; macOS supports `opengl,vulkan,metal,webgpu`; Linux has no WebGPU entry in this change.
- The native editor rejects WebGPU. The runtime developer ImGui overlay is skipped with a log message; RmlUi continues through ordinary RHI geometry.
- Startup runs an embedded-WGSL clear/draw/readback/present probe. Device, surface, or probe failure logs the reason, recreates an OpenGL window/context, and probes the OpenGL fallback.

Both SFML and SDL native windows are supported. Non-OpenGL windows never create a dormant GL context.

## Cook and package

```sh
furye-cli cook Projects/city/city.bin \
  --rhi webgpu --ddc /tmp/fury-webgpu-ddc \
  --manifest /tmp/city.webgpu.cookmanifest.json

furye-cli package Projects/city/city.bin \
  --rhi webgpu --ddc /tmp/fury-webgpu-ddc \
  --output /tmp/city.pak
```

With an isolated DDC, set `FURY_CLOD_ROOT` to the source `Resource/ClusterLOD` directory. Cluster payload loading uses that root (or the DDC's `source/` directory), not the executable-relative default used by an ordinary local cook.

WebGPU cooks include the basic pipeline and runtime-created shaders, including both normal and `LDR` postprocess variants and the file-backed GameUI variant. City cooks enumerate scene targets plus the common basic permutations. Compute/SSBO lighting, GPU cluster rendering, indirect draws/counts, and visibility-buffer permutations are listed as exclusions, never reported as compiled artifacts. Enabling those scene settings at runtime selects ordinary deferred whole-mesh/divisor fallbacks and keeps geometry visible.

A packaged WebGPU launch requires cooked `.vert.wgsl`, `.frag.wgsl`, and `.refl` artifacts. Missing artifacts fail with a cook/package hint; there is no runtime GLSL or SPIR-V fallback.

## WGSL and reflection

Compilation keeps the existing GLSL -> Slang SPIR-V 1.3 path and then uses Tint to emit WGSL. The DDC master version is 4. The Dawn/Tint revision and WGSL binding schema version 1 participate in every WebGPU DDC key.

Reflection schema 4 stores:

- actual stage groups/bindings and visibility;
- uniform member offsets, sizes, default bytes, and target-correct UBO sizes;
- separated texture and sampler entries, dimensions, comparison metadata, and sampler pairs;
- vertex input locations;
- normal and `main_offscreen` vertex entry names.

Vertex resources use group 0 and fragment resources group 1. Pipeline layouts and bind groups are built from the sidecar, not from runtime shader reflection.

## Runtime conventions

- Graphics PSOs are lazy and keyed by shader entries, effective bind-group layouts, vertex layout, topology, raster/blend/depth state, depth bias, attachment formats, and offscreen convention.
- Each draw receives a unique uniform range aligned to the device requirement (256 bytes on the validated adapter). Queue writes never overwrite an earlier draw's range.
- Dynamic VBO/IBO replacement uses ordered preservation and upload copies. Constant-fill vertex attributes use zero stride. RmlUi uses a 20-byte vertex layout with normalized byte color.
- Depth textures use unfilterable texture bindings and non-filtering samplers. Effective resource formats participate in layout, bind-group, and PSO cache keys.
- Camera and shadow projections use [0,1] depth. Offscreen pipelines use the cooked Y-flipped vertex entry and inverted winding; backbuffer viewport/scissor conversion is explicit.
- Backbuffers are non-sRGB. Readback converts BGRA to RGBA and returns bottom-up rows. An owned snapshot is copied before presentation, so post-present screenshots never reference a destroyed swapchain texture.
- CSM and directional/spot shadow shaders check the projected UV footprint explicitly and return lit outside it. Depth samplers may then clamp to edge without smearing edge depth. Other clamp-to-border requests fail clearly.

## Validation and metrics

Focused native commands:

```sh
fury webgpu-device-smoke
fury webgpu-resource-smoke
fury webgpu-draw-smoke
fury webgpu-spike
fury webgpu-binding-spike /tmp/fury-webgpu-task1.5
fury sh9-smoke webgpu
```

Set `FURY_WINDOW=sfml` or `FURY_WINDOW=sdl` to select the window backend. Use `FURY_DDC` for cooked artifacts and `FURY_WEBGPU_PAK` for packaged reflection loading. `FURY_FORCE_NONGL_FAILURE=1` verifies the logged OpenGL fallback.

The maintained feature scenario accepts `--rhi=webgpu`, `--render-thread=0|1`, and the normal screenshot options. `FURY_CLUSTERED=1`, `FURY_GPU_CLUSTER=1`, and `FURY_VISIBILITY=1` exercise the documented fallbacks. `FURY_RESIZE_AT_FRAME` and `FURY_RESIZE_TO` exercise surface reconfiguration.

`FURY_WEBGPU_STATS=1` logs PSO/layout/bind-group cache counters and game/render CPU timing at capture. `FURY_WEBGPU_PAK` plus an empty DDC verifies packaged loading without compiler invocations. Development lanes treat Dawn validation and device-loss errors as failures. ASAN covers engine-owned code; the pinned Dawn SDK itself is not instrumented.
