# Visibility Buffer Rendering

## Overview

The visibility buffer is an opt-in geometry path for GPU cluster LOD. It keeps the existing deferred lighting, sky, transparency, screen-space effects, and postprocessing chain. Eligible clusters write compact per-pixel depth and identity, then material batches resolve the winning surfaces into the normal GBuffer and linear-depth attachment.

Visibility is disabled by default. It activates only when GPU cluster rendering is enabled, the backend has passed the required execution probes, and the target has valid dimensions and a depth attachment. Built-in unmasked opaque static cluster materials are eligible. Masked, custom, wind, skinned, transparent, and other unsupported content retains indirect cluster GBuffer rendering or whole-mesh fallback as available.

## Raster routes

Visible clusters are partitioned after the existing LOD selection and culling. The selected DAG cut and visible-record table are shared with indirect cluster rendering.

- Small projected clusters use one 128-thread compute workgroup per visible-record upper-bound entry. The shader exits early beyond the GPU-written count and skips hardware-routed records.
- Large clusters use indexed indirect hardware visibility draws. Fragment depth testing and color/depth writes are disabled; the atomic visibility word selects the winner.
- A tunable projected-pixel threshold controls the split. Compatibility mode routes every cluster through software and needs no indirect draw support.
- Material resolve runs once per potentially visible mesh/material batch. Empty pixels and records owned by other batches discard. Legacy depth compositing uses LESS.

The raster and resolve routines share near-plane clipping, original-vertex weights, top-left coverage, perspective-correct attributes, and bottom-up viewport addressing. Hardware `primitive_id` is draw-local, including nonzero `firstIndex` draws.

## Packed encoding

Fast mode uses one 64-bit word per pixel:

```text
bits 63..32: sortable positive float depth bits (linear view depth / camera far)
bits 31..7:  visible-record index (25 bits)
bits 6..0:   triangle index within the cluster (7 bits)
empty:       0xffffffffffffffff
```

Depth is clamped to [0,1] and beyond-far fragments are not emitted. Positive IEEE float bit patterns preserve numeric order in this range, so one atomic minimum selects depth and identity together. Equal-depth ties select the lowest record and triangle identity. Budgets are checked before submission: at most 2^25 visible records and 128 triangles per cluster.

Resolve reads the same bytes as 32-bit word pairs and does not require 64-bit shader integers or atomics.

## Metal

Metal requires successful native-MSL 3.1 execution probes for compute and fragment 64-bit buffer atomics, indexed-indirect primitive IDs, packed readback, and 32-bit-pair resolve. Feature activation is based on execution results, not device names. Native MSL is used for software and hardware raster writers because the pinned SPIRV-Cross cannot emit 64-bit MSL atomics.

Native resources are content-hashed and included in cook/pak. Metal resolve remains cross-compiled GLSL. Dynamic and indirect draws encode reflected texture/sampler argument buffers and retain them with their textures until command-buffer completion. Missing or not-yet-uploaded textures use the shared 1x1 fallback in both direct and argument-buffer bindings. Compute and fragment writes are ordered before resolve through RHI barriers and no-clear render-pass resumes.

## Vulkan and MoltenVK compatibility

Capable native Vulkan devices can use the packed 64-bit software and hardware routes. Optional features are queried and enabled without raising legacy device requirements: shader int64, buffer int64 atomics, fragment stores/atomics, primitive-ID-related support, shader draw parameters, and indirect count/multi-draw where needed.

Devices without the packed requirements can use the synchronized 32-bit software-only path:

```text
clear depth and identity
raster pass 1: atomicMin(depth)
barrier
raster pass 2: if depth matches the frozen value, atomicMin(identity)
barrier
resolve the depth/identity pair
```

Freezing depth before identity selection prevents mixed-fragment pairs and preserves the packed tie-break. This path needs no 64-bit atomics, indirect count, or hardware primitive IDs. MoltenVK on this Apple M4 Pro reports no buffer int64 atomics, primitive IDs, or indirect count and runs this compatibility mode.

Vulkan-only shader cooking emits SPIR-V and reflection without requiring MSL emission. Metal uses native MSL for the packed writers instead of trying to cross-compile those variants.

## Controls and diagnostics

Render settings persist `visibility_buffer` (default false) and `visibility_software_threshold` (default 64). Environment overrides are:

- `FURY_VISIBILITY_BUFFER=1`: request visibility.
- `FURY_VISIBILITY_THRESHOLD=<pixels>`: software route threshold.
- `FURY_VISIBILITY_SOFTWARE_ONLY=1`: force all eligible records through software on packed-capable devices.
- `FURY_VISIBILITY_DEBUG=1`: frame-30 dispatch, winner, and rejection diagnostics.
- `FURY_VISIBILITY_CPU_REFERENCE=1`: same-frame CPU/GPU comparison at frame 30.
- `FURY_VISIBILITY_DUMP_WORDS=<path>`: packed width, height, and words at frame 30.
- `FURY_VISIBILITY_FORCE_UNSUPPORTED=1`: force the execution probe to fail for fallback testing.

On-demand statistics report requested versus active mode, compatibility mode, software/hardware records and unique triangles, coverage, resolve batches/pixels, overflow, fallbacks, and a specific fallback reason. Raster and resolve CPU millisecond fields measure command recording, not GPU execution. Normal frames do not read statistics back from the GPU.

## Verification commands

Build focused targets:

```bash
cmake --build build --target fury furye furye-cli rhi_visibility_tests rhi_indirect_tests visibility_raster_tests -j8
```

Run native and API probes:

```bash
./build/rhi_visibility_tests
./build/rhi_indirect_tests
./build/visibility_raster_tests
./examples/fury metal-visibility-smoke
./examples/fury vulkan-visibility-smoke
./examples/fury metal-indirect-smoke
```

Run Metal route comparisons:

```bash
FURY_VISIBILITY_BUFFER=1 FURY_VISIBILITY_THRESHOLD=64 \
python3 -I tests/cluster_lod_render.py --backend metal --artifacts /tmp/visibility-hybrid

FURY_VISIBILITY_BUFFER=1 FURY_VISIBILITY_THRESHOLD=1 \
python3 -I tests/cluster_lod_render.py --backend metal --case leaf_parity --artifacts /tmp/visibility-hardware

FURY_VISIBILITY_BUFFER=1 FURY_VISIBILITY_THRESHOLD=1024 \
python3 -I tests/cluster_lod_render.py --backend metal --case leaf_parity --artifacts /tmp/visibility-software
```

Run source-free packaged Metal and Vulkan checks:

```bash
PACKAGED_TEST_REPLACE=1 PACKAGED_TEST_KEEP=1 OUT_DIR=/tmp/visibility-packaged \
FURY_VISIBILITY_BUFFER=1 FURY_VISIBILITY_THRESHOLD=64 tests/cluster_lod_packaged.sh
```

Run resize/toggle/reload/off-screen soak:

```bash
cd examples
./fury ../tests/lua/visibility_soak.lua --rhi=metal --render-thread=1
./fury ../tests/lua/visibility_soak.lua --rhi=vulkan --render-thread=1
```

Run the dense/subpixel multi-material benchmark:

```bash
python3 -I tests/cluster_lod_perf.py --backend metal --scene dense --skip-tracy \
  --visibility-threshold 64 --artifacts /tmp/visibility-dense-perf
```

The dense scene adds 48 small tank instances sharing the existing five materials. `FURY_CLUSTER_DENSE` controls the instance count in `Player.lua`.

## Measured results

- Native CPU/RHI tests and the Metal packed, resize, indexed-primitive, software-raster, and hardware-raster probes pass.
- Metal hybrid passes all five cluster regression cases. Hardware and software leaf-parity cases also pass, with image means below the established 0.75 tolerance.
- The same-frame software CPU reference has three adjacent-triangle edge disagreements out of about 769k candidate fragments. All-hardware comparisons retain a small fixed-point/edge-raster difference set; final images remain within tolerance.
- Vulkan/MoltenVK compatibility resolves 1536 software records with zero hardware records and 545837 pixels, matching Metal software mode. The Vulkan compatibility scene is AddressSanitizer-clean. All five Vulkan cluster regression cases pass, including budget fallback and transformed selection.
- Normal and ASAN Vulkan soaks complete with no visibility-specific errors. Shared resize, particle, and descriptor validation noise remains in the common harness.
- Source-free packaged Metal hybrid and Vulkan compatibility runs pass without source shaders or a host DDC. Forced unsupported execution reports `visibility execution probe failed` and retains legacy rendering.
- At threshold 64, the corrected 56-instance dense scene selects 12866 clusters and 987310 triangles. Visibility routes 12617 records through software and 247 through hardware, with five resolve batches and about 7.23 MiB of visibility plus record storage. Initial measurements are slower than indirect cluster rendering on this host: about 9.19 ms versus 8.66 ms whole-frame CPU and 7.75 ms versus 7.40 ms GBuffer command-recording CPU. These figures do not establish a speedup and are not GPU timings.
- Threshold 1 measured 9.196 ms, threshold 64 measured 9.193 ms, and threshold 1024 measured 9.310 ms whole-frame CPU on the dense scene. Threshold 64 remains the default by a small margin; none of these modes outperformed indirect cluster rendering on this host.
- Direct visibility-versus-indirect HDR comparisons measure about 0.25 mean absolute pixel difference.
- After a reviewed refresh of 10 canonical OpenGL/Metal baselines and the upstream normal-map fixture update, both full render lanes pass 42/42 with visibility disabled and enabled. The merged upstream normal-map fix also passes 36/36 stress captures with byte-stable output.
- Final merged normal verification passes 37 headless tests with one expected precondition skip, 12/12 editor UI tests in both render-thread modes, 15/15 CTest entries with two platform-gated skips, and 5/5 Metal and Vulkan cluster comparison cases.
- ASAN verification passes the same 37 headless tests with one expected precondition skip and completes Metal and Vulkan visibility soaks with no sanitizer findings. Source-free packaged Metal hybrid and Vulkan compatibility runs pass with active routes, cooked resolve shaders, and no capacity overflow.
- The 120-frame visibility soak completes on Metal with render thread enabled and under Vulkan ASAN with toggles, reloads, resizes, and off-screen instances. Metal reports no cluster or resolve errors after depth-target preflight. Pre-existing resize/particle/descriptor validation noise remains in the shared soak harness.
- A masked-material run uses four visibility resolve batches and one alpha-tested indirect batch, accounts for all 1536 records, and reports one expected material fallback with no texture or indirect preparation errors. Tank, dense, masked, transparency, and Cluster LOD/ID captures have been visually reviewed.
- Metal GPU timestamps are unavailable on this host. MoltenVK compatibility results are functional evidence, not native Vulkan performance evidence.

## Native Windows Vulkan acceptance

Tasks 7.4-7.6 remain unrun on this macOS host: native Windows 64-bit and compatibility validation with validation layers, gfxrecon capture/replay of mixed routes, and native-driver performance measurements. No native Windows correctness, capture, or performance claim is made here.
