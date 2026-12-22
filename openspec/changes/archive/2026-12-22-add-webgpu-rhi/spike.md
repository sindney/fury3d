# add-webgpu-rhi - technical spike evidence

## 1.1 Native prerequisites and baselines

Verified 2026-12-21 on macOS 26.6.2 (arm64, Apple M4 Pro), Xcode 26.6, Apple clang 21.0.0, CMake 4.3.4, Ninja 1.13.2, Git 2.50.1, and Python 3.9.6. `depot_tools`, `gclient`, and `autoninja` are not installed; Dawn's CMake dependency fetch does not require them. Native Windows validation is unavailable on this host.

`add-window-platform-abstraction` is merged at `f47541e` and archived under `openspec/changes/archive/2026-12-21-add-window-platform-abstraction/` with 32/32 tasks complete. Its final headless lane is 43 pass, 1 expected skip, 0 fail. `NativeWindowDesc` exposes backend-neutral Cocoa/Win32 handles and non-OpenGL window creation is available.

The existing `examples/fury` binary predates the window-platform merge and fails required animated-content checks. The baseline runs used `/tmp/fury-sdl-bin/fury`, built from a tree identical to `f47541e`, with Metal, Vulkan, and SDL enabled. Each scenario used:

```sh
python3 tests/render_baseline.py --scenario <feature_hdr_off|feature_hdr_on> --backend <opengl|metal|vulkan> --binary /tmp/fury-sdl-bin/fury --artifacts /tmp/fury-webgpu-task1.1/postmerge-<backend>
```

All six runs passed semantic backend/HDR metadata and animated-content temporal checks at 1280x720, frame 40.

| Backend | Scenario | Mean diff | Max diff | Fraction > 8 | Result |
| --- | --- | ---: | ---: | ---: | --- |
| OpenGL | HDR off | 0.2596 | 57 | 0.011411 | Existing smoke/HUD drift above 0.004 |
| OpenGL | HDR on | 0.3155 | 84 | 0.010879 | Existing smoke/HUD drift above 0.004 |
| Metal | HDR off | 0.2932 | 57 | 0.011500 | Existing smoke/HUD drift above 0.004 |
| Metal | HDR on | 0.3155 | 84 | 0.010879 | Existing smoke/HUD drift above 0.004 |
| Vulkan | HDR off | 2.4970 vs Metal actual | 192 | 0.149728 | No approved feature baseline |
| Vulkan | HDR on | 3.0828 vs Metal actual | 114 | 0.215975 | No approved feature baseline |

The OpenGL/Metal fraction threshold mismatch is the pre-existing campfire smoke and HUD drift recorded in the window-platform baseline notes; mean, maximum, semantic, and temporal gates pass. Vulkan runs through MoltenVK 1.4.2 on the Apple M4 Pro, not a native Vulkan driver. Its feature captures are complete but `tests/baselines/vulkan/` has no approved `feature_hdr_off` or `feature_hdr_on` images, so these are recorded captures rather than newly approved baselines.

Fresh artifacts are under `/tmp/fury-webgpu-task1.1/postmerge-{opengl,metal,vulkan}/`. Checked-in approved baselines were not modified; before/after SHA-256 checks matched.

## 1.2 Dawn/Tint dependency and build

Dawn and matching Tint are vendored as `engine/ThirdParty/dawn` at `3c897ef8683353da7a16b53ccf2a5a46a2e3b920` (upstream commit time 2026-12-20T23:41:22-08:00). The user explicitly approved running Dawn's upstream CMake, dependency-fetch, and code-generation scripts on 2026-12-21.

The standalone minimal probe configure used `DAWN_FETCH_DEPENDENCIES=ON`, a shared monolithic runtime, Metal only, no samples/tests/benchmarks/protobuf/GLFW/Vulkan/null backend, and Tint with SPIR-V input plus WGSL input/output. `cmake --build build-webgpu/dawn --target webgpu_dawn tint -j 8` exited 0 and produced:

- `build-webgpu/dawn/src/dawn/native/libwebgpu_dawn.dylib` (18 MiB)
- `build-webgpu/dawn/src/tint/libtint_api.a` plus component libraries
- `build-webgpu/dawn/tint` (10 MiB)

The Fury integration adds opt-in `FURY_RHI_WEBGPU` and independent `FURY_WITH_TINT`, verifies the Dawn commit at configure time, disables unused components, stages the monolithic runtime, and adds the C-API `WgpuCompat` layer. An isolated configure with WebGPU/Tint enabled and Vulkan/Kraut/Tracy disabled exited 0. `cmake --build build-webgpu/engine --target fury -j 8` completed all 1996 steps with exit 0. `/tmp/fury-webgpu-bin/fury` (34,693,320 bytes) and staged `libwebgpu_dawn.dylib` (18,437,240 bytes) were verified. No `examples/` binaries were touched.

## 1.3 Native device, triangle, surface, and readback

`fury webgpu-spike` creates a native window through the existing platform abstraction with `WindowGraphicsApi::None`, attaches a CAMetalLayer when needed, requests a real Dawn adapter/device, renders a WGSL triangle offscreen and to the window, and maps the offscreen result through a 256-byte-row staging buffer. Uncaptured errors and device loss fail the probe.

The isolated build and default-SFML runtime both exited 0. Runtime output:

```text
webgpu-spike: adapter=Apple M4 Pro backend=5
webgpu-spike: center_rgba=0,255,0,255
webgpu-spike: surface_format=27 present_status=1
webgpu-spike: dawn=3c897ef8683353da7a16b53ccf2a5a46a2e3b920 offscreen=1 surface=1 validation_errors=0 PASS
```

The surface format is BGRA8Unorm and queue completion was observed before shutdown. Logs are under `/tmp/fury-webgpu-task1.3/`; stderr was empty.

## 1.4 Real GLSL -> SPIR-V -> WGSL compilation

The first probe established that Slang 2026.19 emits SPIR-V 1.5 by default, while the pinned Tint validates SPIR-V 1.3. `ShaderCompiler.cpp` now sets both the Slang target and request profile to `spirv_1_3`; adding only the capability does not change the emitted version. The existing row-major to column-major decoration correction is retained.

With the 1.3 profile, every tested vertex stage (11/11), `GBufferNoTexture`, and all final HDR/LDR fragment stages passed immediately. Three source portability issues remained and were fixed without suppressing diagnostics:

- `Lambert/GBuffer.glsl`: the normal-map sample is hoisted beside the diffuse sample, before alpha-test discard and varying branches. All static, skinned, vegetation, instanced, and two extra billboard permutations pass default Tint and WGSL validation.
- `SH9.glsl`: finite-range comparisons replace `isnan`/`isinf`, which Tint cannot represent in WGSL. `Probe/SH9Golden.glsl` and `Atmosphere/AmbientSH.glsl` pass both stages.
- `Lambert/ProbeVolume.glsl`: retry/quality loops no longer use `break`/`continue` across Slang's generated switch CFG, and single-level probe/GBuffer reads use explicit LOD 0. Both stages pass default Tint and WGSL validation after these changes.

Tint emits `main_inner` plus a stage-correct `main` wrapper. GBuffer MRT and `gl_FragDepth` map to two location outputs plus `@builtin(frag_depth)`. Matrix layout and member offsets match the inspected WGSL, including the 64-joint 4288-byte globals block. GLSL uniform initializers are not emitted as WGSL initializers and remain required in the CPU sidecar. Combined samplers split into texture and sampler bindings; groups are assigned explicitly by the binding probe rather than assumed.

The initial probe produced 27 validated WGSL stages before the final ProbeVolume fixes; the final tracked sources pass all representative stages. Artifacts and diagnostics are under `/tmp/fury-webgpu-task1.4/`, `/tmp/fury-webgpu-task1.4-sh9-fixed/`, and `/tmp/fury-webgpu-task1.4-sh9-fixed-v5/`. The existing backend compiler lane also passed `furye-cli shaderc --all`: 847/847 shader/target compilations.

## 1.5 Deterministic binding reflection and render validation

A focused GLSL fixture compiles through Slang SPIR-V 1.3. The spike allocator identifies combined sampled-image variables, preserves their texture and globals bindings, rewrites vertex resources to group 0 and fragment resources to group 1, and assigns sampler bindings in sorted source-binding order above the highest occupied binding. Tint receives the resulting explicit `sampler_mappings`; its inspector output confirms the separated resources.

`binding.refl.json` records the schema, stage entries, globals group/binding/size/member/default data, and actual texture/sampler groups and bindings. The native probe loads this sidecar and the emitted WGSL, creates explicit bind-group layouts, and renders a textured quad. Runtime output:

```text
webgpu-binding-spike: stride=256 left_rgba=255,0,0,255 right_rgba=0,0,255,255
webgpu-binding-spike: validation_errors=0 PASS
```

Two consecutive draws use one fragment bind group with dynamic offsets 0 and 256 into distinct uniform ranges. The first draw is red and the second blue; all 2048 pixels in each half match, proving the second queue write did not overwrite the first draw's values. Artifacts are under `/tmp/fury-webgpu-task1.5/`, including `binding.rgba` and runtime logs.

## 1.6 Final technical gate

The cooked vertex WGSL contains both `main` and `main_offscreen`. The offscreen entry invokes the ordinary stage body and negates final clip Y; runtime pipeline creation selects an entry from reflection without editing shader text. A 2x2 texture with white top and half-intensity bottom rows makes orientation visible in a fullscreen textured pass.

Final runtime output:

```text
webgpu-spike: adapter=Apple M4 Pro backend=5
webgpu-binding-spike: stride=256 offscreen_top_r=255 offscreen_bottom_r=128
webgpu-binding-spike: backbuffer_top_r=128 backbuffer_bottom_r=255
webgpu-binding-spike: outside_shadow_rgba=255,255,255,255
webgpu-binding-spike: validation_errors=0 PASS
```

The offscreen Y-negated entry produces top intensity 255 and bottom 128; the normal backbuffer entry produces the documented inverse sampling orientation, top 128 and bottom 255. Each quadrant has 1024 matching pixels, and the two uniform ranges remain independent. Surface readback is BGRA-aware; the initial checker incorrectly assumed RGBA even though the raw BGRA pixels were correct.

The shadow probe clears a depth map to 0 and compares reference 1 with LessEqual plus clamp-to-edge. An out-of-range coordinate returns white only through the explicit lit-outside branch, proving the required behavior differs from silent clamp-to-edge. All probes passed with zero validation errors. Logs and raw images are under `/tmp/fury-webgpu-task1.6-v2/`; the failed channel-assumption run is retained under `/tmp/fury-webgpu-task1.6/`.

G1 is green: native Dawn, representative Tint conversion, deterministic binding reflection, stable per-draw uniform ranges, Y handling, and shadow-border behavior are all viable on the macOS spike host.
