# Visibility Buffer Handover - 2026-11-24

## Status

- Change: `add-visibility-buffer`
- Branch: `feature/visibility-buffer`, based on upstream `942cbf5` (`fix(rendering): retain pooled textures and correct sphere mapping`).
- Working tree: uncommitted and unpushed, as required.
- OpenSpec: **40/40 tasks checked complete**.
- Metal software, hybrid, and all-hardware visibility render correctly.
- Vulkan/MoltenVK 32-bit two-pass compatibility renders correctly.
- Source-free Metal and Vulkan packaged runs pass with visibility active.
- Native Windows Vulkan tasks 7.4-7.6 are complete. The accepted native capture uses the validated 32-bit two-pass path because the AMD 8060S driver fails the dynamic packed-atomic execution probe.
- All macOS verification is complete, including normal and ASAN suites and source-free Metal/Vulkan packages. The change is ready to archive.

## Major fixes since the previous handover

### Raster and resolve

- Unified software, hardware, CPU-reference, and resolve viewport addressing on the bottom-up convention used by offscreen Metal and Vulkan. This removed stretched polygons and the very low hardware resolve count.
- `FURY_VISIBILITY_SOFTWARE_ONLY=1` now reaches culling correctly, so no records are stranded on a disabled hardware route.
- Added the required hardware-fragment-write to resolve-read barrier. Metal barriers close the active encoder and resume with load/no-clear.
- Hardware interpolates unclamped linear depth, rejects beyond-far fragments, and clamps only when packing.
- CPU, native MSL, GLSL, and resolve use a shared top-left coverage rule. Interpolation keeps residual `w2 = 1 - w0 - w1` to preserve depth precision.
- Resolve normalizes per-vertex normals and tangents like indirect GBuffer.
- Added a native 8x8 fixture that compares complete software and hardware packed visibility buffers exactly.
- Nonzero-`firstIndex` probe evidence: Metal primitive IDs remain draw-local (0 and 1).

### Metal argument buffers and state

- Cross-compiled resolve textures live in Metal argument buffers. Dynamic draws now encode reflected texture/sampler arguments, declare texture reads, and retain the argument buffer and textures until command-buffer completion.
- Raw numeric storage bindings are cleared when the shader module changes.
- Current-target depth attachment is exposed through RHI. Cluster work falls back before creating pipelines when a transient resize target has no depth attachment.
- Vulkan pipeline creation rejects null native shader handles instead of crashing in MoltenVK.

### Routing and fallback

- Visibility requests without GPU cluster rendering do not activate or schedule a probe. Legacy rendering remains intact.
- Upstream gathering allows visibility-requested compute/storage-capable Metal and Vulkan devices without indirect count, letting MoltenVK reach its compatibility probe.
- Pending/failed probes and unsupported materials with unavailable indirect rendering take whole-mesh fallback before geometry output.
- Mesh buffers are uploaded before their preflight checks. Per-frame buffer allocations are checked before submission.
- Fallback-only diagnostics are logged when no cluster buffers are accepted.
- `FURY_VISIBILITY_FORCE_UNSUPPORTED=1` verifies requested-but-inactive fallback with `reason=visibility execution probe failed`.

### Shader compilation and cook

- Fixed self-referential `std::vector::assign` in `ParseUniformDefaults` (ASAN-confirmed UAF).
- Shader work items are copied before resolve permutations append to the same vector (fixes empty shader paths).
- `ShaderCompileInput::emitMsl` allows Vulkan-only SPIR-V plus reflection without requiring MSL. Metal packed writers remain native MSL; Metal does not cross-compile GLSL packed64/hardware visibility variants.
- `VisibilitySoftware64` and `VisibilityHardware64` no longer fail Metal cook for unsupported MSL 64-bit atomics.
- Packaged assertions cover active routes, resolve, compatibility mode, cooked resolve permutations, and Vulkan `VisibilitySoftware32`.

## Verified evidence

### Metal

- Default-off cluster regression: 5/5 passing.
- Hybrid visibility regression: 5/5 passing.
- Hardware and software leaf parity: passing with image means below 0.75.
- Native CPU/RHI tests and Metal packed, resize, primitive-ID, software, and hardware smokes pass.
- CPU software reference: 3 adjacent-triangle edge mismatches out of about 769k candidates. All-hardware has a small fixed-point/edge difference set; final images pass tolerance.
- Visibility versus indirect HDR images: mean absolute difference about 0.25.
- Cluster LOD, Cluster ID, and restoration to None verified visually.
- Masked test: four visibility resolve batches plus one alpha-tested indirect batch, all 1536 records accounted for, zero texture or indirect preparation errors, one expected material fallback.
- 120-frame Metal soak passes render-thread 0 and 1. After depth preflight, cluster/resolve errors are zero. Shared resize/particle noise predates this change.

### Vulkan/MoltenVK

- Compatibility activates with all 1536 records on software, zero hardware records, and 545837 resolve pixels, matching Metal software mode.
- Vulkan compatibility scene is ASAN-clean.
- Source-free packaged Vulkan compatibility passes with no source shaders or host DDC.
- Forced unsupported probe reports `Visibility fallback ... active=0 ... reason=visibility execution probe failed` and retains legacy rendering.
- Vulkan ASAN and normal soaks both complete 120 frames with 12 toggles, 4 reloads, 24 resizes, and 8 off-screen transitions. No visibility-specific errors remain; shared resize/descriptor validation noise remains.
- Full Vulkan compatibility regression: 5/5 passing. Vulkan masked content uses whole-mesh fallback when indirect GBuffer is unavailable. Vulkan Cluster LOD/ID/None captures are distinct and restore correctly.

### Packaging and performance

- Final merged normal lanes: headless 37 pass, 0 fail, 1 expected precondition skip. Editor UI: 12/12 on render-thread 0 and 1, including upstream `texture_lifetime`. CTest: 15/15 with two expected Vulkan indirect-count skips. Metal and Vulkan cluster suites: 5/5 each. The final visibility-enabled render lane passes 42/42 with argument-buffer fallback integration.
- ASAN: 37 headless passes with one expected precondition skip and zero sanitizer findings; Metal and Vulkan 120-frame visibility soaks complete with zero sanitizer findings. Shared resize/toggle logging and validation noise remains as previously documented.
- Source-free packaged Metal and Vulkan runs pass with visibility active, correct route counts, cooked resolve permutations, and zero capacity overflow or unexpected fallbacks. Normal binaries remain in `examples/`; ASAN binaries are isolated in `/tmp/fury-asan-bin`.
- Original full render lanes with visibility disabled and enabled both reported 28 pass / 14 fail with identical failing test sets and metrics. Clean HEAD reproduced the same 14 failures; its 40-test manifest lacks only the two new visibility soak entries. The drift came from post-baseline scene, shader, and vegetation commits.
- User-approved refresh of the 10 canonical OpenGL/Metal baseline pairs resolved the 13 shared drift failures. Upstream `942cbf5` then changed the normal-map fixture and sphere mapping; the two normal-map PNGs were refreshed again after visual review, with no JSON, tolerance, or mask changes.
- Merged upstream verification: 36/36 normal-map stress captures passed with byte-stable output across OpenGL/Metal, visibility off/on, and active clustered mode. Both full render lanes passed 42/42. Logs are under `/tmp/visibility-upstream-stress` and `/tmp/visibility-render-{disabled,enabled}-942cbf5`.

- `tests/cluster_lod_packaged.sh` passes Metal hybrid and Vulkan compatibility without sources or host DDC.
- Dense scene: 56 candidate instances, 12866 selected clusters, 987310 triangles, five materials.
- Threshold 64: 12617 software and 247 hardware records, 5 resolve batches, about 7.23 MiB visibility plus record storage.
- Whole-frame CPU: indirect 8.662 ms, visibility threshold 64 9.193 ms, threshold 1 9.196 ms, threshold 1024 9.310 ms. Threshold 64 remains the default. No speedup is claimed and these are not GPU timings.
- Metal GPU timestamps remain unavailable. MoltenVK compatibility is functional evidence, not native Vulkan performance evidence.

### Native Windows Vulkan (2026-12-03)

- Host: Windows 11, AMD Radeon(TM) 8060S Graphics, AMD proprietary driver 26.10.1 (LLPC), Vulkan API 1.4.359.
- Constant-index packed compute/fragment atomics pass, but the new 16-word dynamic probe rejects the driver's packed winner/addressing results. Compatibility mode activates from execution evidence; no device-name fallback is used.
- All five scene comparisons pass with validation in both render-thread modes. Dense, masked, overflow, soak, and source-free packaged lanes also pass. Shared descriptor/resize warnings in the soak remain documented.
- Native validation fixes cover offscreen semaphore signaling, vertex atomic feature enablement, and render-thread startup publication. The standalone render-thread smoke passes.
- Native GPU `pass_gbuffer` means: tank indirect 1.061 ms versus compatibility visibility 4.549 ms; dense indirect 2.439 ms versus visibility 6.090 ms. CPU and route/resolve statistics are in `docs/VISIBILITY_BUFFER.md` and `test-artifacts/windows-vulkan/perf/`.
- `sindney/gfxrecon-gui` v0.0.3 captures and replays a masked compatibility frame with zero validation errors or warnings and image mean difference 0.0187. This satisfies the accepted 32-bit fallback capture requirement in task 7.5.

## Completion

- Native Windows acceptance is complete. The validated 32-bit two-pass capture satisfies task 7.5 when dynamic packed execution fails; no additional supported device is required.

## Important source locations

- `engine/Fury/ClusterRenderer.cpp`: routing, preflight, raster/resolve integration, diagnostics, timing.
- `engine/Fury/ClusterVisibilityShaderSources.h`: native MSL writers and resource keys.
- `engine/Fury/RHI/Metal/MetalCommandList.cpp`: barriers, module binding, dynamic argument encoding.
- `engine/Fury/RHI/Metal/RHIMetalDevice.cpp`: in-flight argument retention.
- `engine/Fury/RHI/Vulkan/VulkanCommandList.cpp`: barriers, pass resumes, native pipeline guards.
- `engine/Fury/ShaderCompiler.cpp`: scalar defaults and optional MSL emission.
- `engine/Fury/CookPipeline.cpp`: target filtering, work-item ownership, native resources.
- `examples/Resource/Shader/Visibility*`: canonical raster, resolve, and Vulkan writers.
- `tests/cluster_lod_render.py`: enabled Metal and Vulkan cases.
- `tests/cluster_lod_packaged.sh`: source-free active visibility assertions.
- `tests/cluster_lod_perf.py`: dense benchmark and threshold controls.
- `tests/lua/visibility_soak.lua`: toggles, reloads, resize, off-screen stress.
- `docs/VISIBILITY_BUFFER.md`: architecture, commands, evidence, and unrun host lanes.

## Commands

```bash
cmake --build build --target fury furye furye-cli rhi_visibility_tests rhi_indirect_tests visibility_raster_tests -j8
./build/rhi_visibility_tests
./build/rhi_indirect_tests
./build/visibility_raster_tests
./examples/fury metal-visibility-smoke
./examples/fury vulkan-visibility-smoke
```

```bash
FURY_VISIBILITY_BUFFER=1 FURY_VISIBILITY_THRESHOLD=64 \
python3 -I tests/cluster_lod_render.py --backend metal --artifacts /tmp/visibility-hybrid

FURY_VISIBILITY_BUFFER=1 FURY_VISIBILITY_THRESHOLD=64 \
python3 -I tests/cluster_lod_render.py --backend vulkan --artifacts /tmp/visibility-vulkan

PACKAGED_TEST_REPLACE=1 PACKAGED_TEST_KEEP=1 OUT_DIR=/tmp/visibility-packaged \
FURY_VISIBILITY_BUFFER=1 FURY_VISIBILITY_THRESHOLD=64 tests/cluster_lod_packaged.sh

python3 -I tests/cluster_lod_perf.py --backend metal --scene dense --skip-tracy \
  --visibility-threshold 64 --artifacts /tmp/visibility-dense-perf
```

## Cautions

- Do not compare record IDs across runs; slots are allocated by atomics. Use same-frame records or physical image/depth comparisons.
- Keep feature default-off and leave all work uncommitted.
- The native Windows tasks must not be marked complete from MoltenVK evidence.
- Pre-existing resize, particle, and descriptor validation noise in the shared soak is not claimed as fixed by this change.
