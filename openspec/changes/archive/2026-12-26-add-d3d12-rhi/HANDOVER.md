# D3D12 RHI implementation handover

Date: 2026-12-26
Branch: `master`
OpenSpec change: `add-d3d12-rhi`
Status: **70/70 tasks complete**. No commit has been created. No build or test agent is active.

## Scope decision

D3D12 visibility-buffer work remains removed. Mesh-cluster and indexed indirect rendering remain in scope. Other backends' visibility behavior is unchanged. Do not resume visibility work.

The reduced matrix is 201 core permutations, 597 permutation DXIL files and 201 sidecars. With `D3D12IndirectConversion`, the expected manifest total is 799 entries. Production uses SM6.0 only.

## Verified final evidence

### Compiler, cook, CLI, and pak

The final compiler with indirect root-constant/CBV allocation fixes passed all four suites:

- `d3d12_shaderc_cli.py`: 201/201 core permutations, 597 permutation DXIL, 201 sidecars, no visibility entries. Mixed D3D12/Vulkan, unknown-target, and injected-failure lanes passed.
- `d3d12_cook_pipeline.py`: 201 permutations and 799 manifest entries. The test's zero-role Counter comparisons were fixed.
- `d3d12_pak_pipeline.py`: 858 pak entries, all 799 shader keys verified, isolated Slang-less/DXC-less scene boot, zero compiler modules loaded. Negative missing-artifact lanes passed.
- `d3d12_cook_cli.py`: 20 passed, 0 failed, 0 skipped.

Artifacts are under `test-artifacts/d3d12-{shaderc,cook-pipeline,pak,cook-cli}-reaccept*` and their `*-suite.log` files.

### Production command and indirect suite

Latest `D3D12CommandStateTests` result in both normal and forced-compute-failure lanes: **557 checks, zero failures, zero validation errors**.

Reports:

- `test-artifacts/d3d12-handover-command-state-report.txt`
- `test-artifacts/d3d12-handover-command-state-forced-report.txt`

Coverage includes descriptors/CBVs, static/skinned/divisor/constant-fill layouts, PreZ, `gl_FragDepth`, depth bias, storage clears, compute-to-graphics, copies/blits, layered targets, readback continuation, indirect conversion/identity/count/chunking, and three queued indirect frames with distinct native allocations.

Indirect smoke passes normally and with `FURY_INDIRECT_SMOKE_CAPACITY=16385` (two chunks), reporting `mode=gpu-converted-root-constant`, `gpuCount=2`, `id3=3`, `id7=3`, `id11=0`, and `PASS`.

### Runtime and editor

- Full editor suite: 18/18 in both render-thread lanes, with post-reload thumbnail assertions and no missing-index-buffer errors.
- HDR-off/on documented commands: active D3D12 and byte-identical approved baselines.
- Tank mesh cluster: 5/5 cases with exact selected sets and image parity. Leaf is 1533 clusters/134660 triangles, adaptive near/far 1524/1503 and 128724/120700 triangles, budget 27, and zero validation errors. Summary: `test-artifacts/d3d12-cluster-lod-reaccept/summary.json`.
- Editor `cluster_settings_debug` and `cluster_lod_editor`: 2/2 in both lanes with real activation and no validation errors.
- `render_cluster_lod_d3d12` is registered in `tests/manifest.json`.
- SH9/probe-volume smoke commands return success.

## Current implementation notes

- Production `D3D12Indirect.cpp` is integrated into CMake, the device, and command recording. Repeat preparation uses replacement native argument allocations retained by frame fences.
- Device initialization validates compute/SSBO execution through the packaged conversion kernel. `FURY_D3D12_FORCE_COMPUTE_PROBE_FAILURE=1` leaves capabilities disabled and preserves basic fallback rendering.
- `ClearStorageBuffer` now supplies the required non-shader-visible CPU UAV and shader-visible GPU UAV to `ClearUnorderedAccessViewUint`.
- The compiler reserves the indirect root constant at `b0,space0`, allocates loose vertex globals after it, and emits matching final reflection.
- `RenderMeshLambert` skips draws until shader/mesh/index resources are ready. The save/open UI test verifies a valid thumbnail after reload.
- `DeferredPipeline::LogClusterDiagnostics` now includes GPU cluster counts and the first packed light, which is useful for the remaining lighting investigation.
- `docs/D3D12.md`, `docs/ARCHITECTURE.md`, and `docs/CLI.md` were updated. The command-state documentation reports 557 checks.
- Temporary shader debug outputs were restored. `SunLight.glsl` and `ClusteredLight.glsl` contain their production lighting calculations.

## Resolved lighting investigation (task 8.2)

Task 8.2 is complete. D3D12 matches the current execution-matched Vulkan reference; the reported OpenGL mismatch was caused by different GBuffer albedo, not by clustered assignment or directional-light uniforms.

Clean final evidence under `test-artifacts/d3d12-lighting-parity/`:

- `clustered_materials_hdr`: mean 0.0000, max 1, frac>8 0 versus current Vulkan.
- `clustered_normal_mapped_hdr`: mean 0.0072, max 10, frac>8 0.000002 versus current Vulkan.
- `clustered_dense_hdr`: mean 0.0000, max 1, frac>8 0 versus current Vulkan.
- `clustered_overflow_hdr`: semantic gate passed with 7370 dropped entries at the cap of 128 per cluster. It exits before screenshot/meta output by design.
- `D3D12CommandStateTests`: 557 checks, zero failures, zero validation errors in both normal and forced-compute-probe-failure lanes.
- The earlier direct `ClusterAssign` fixture produced 2304 valid assignments, and task 8.6's tank cases verified exact CPU/GPU selected sets.

The procedural materials fixtures contain four white local lights and no directional light. The saved warm-directional experiment also had a `dirlight_shader` load failure, so it was not valid image evidence.

OpenGL's ground GBuffer albedo is `(255,242,153)`, exactly the authored `0.5` gray plus the emissive material's `(1.0,0.45,0.1)` `ambient_color`. D3D12 and Vulkan retain the authored neutral `(128,128,128)` ground. Both backends do show the emissive ambient value in some later sphere draws, confirming shared material-state leakage whose draw-order effects differ on OpenGL. The approved Metal reference is neutral as well. Shared material binding and the OpenGL baseline were left unchanged; use current Vulkan for clustered-light parity.

Temporary CPU constant-shadow diagnostics were removed, and both `fury` and `d3d12_command_state_tests` were rebuilt before the final runs.

## Native capture: complete (5.4, 5.7, 8.7, 8.8)

GFXReconstruct v1.0.4 is installed at `D:/Software/gfxreconstruct-v1.0.4-windows-msvc/gfxreconstruct-v1.0.4`, with source at `D:/git/gfxreconstruct`. Capture commands and results are documented in `docs/D3D12.md`; detailed evidence is under `test-artifacts/d3d12-gfxrecon/CAPTURE_REPORT.md`.

- Command-state capture: 557 checks and 29 frames, with 433 transitions, 28 UAV barriers, and 161 subresource-specific transitions.
- Indirect smoke: conversion at index 631, UAV/indirect-argument barriers at 632-633, and `ExecuteIndirect` at 702 with named resources.
- Queued indirect execution: two-chunk calls with distinct native argument handles 525, 553, 560, and 567 across the initial and three queued frames.
- Resize/lifetime: 24 resize cycles and 10 startup/shutdown cycles.
- All four accepted captures replay with `--validate --sync` and zero D3D12/GFXReconstruct errors.
- `FURY_D3D12_DISABLE_INFO_CALLBACK=1` is required only for v1.0.4 capture replay compatibility. Ordinary runs retain the engine callback and still pass both 557-check lanes plus indirect smoke after capture DLL teardown.

A D3D12-enabled source `gfxrecon-convert` build was used for JSONL audits. The distributed converter lacks D3D12 support. Failed initial replay evidence without the callback option is retained for diagnosis but is not acceptance evidence.

## Hardening: 10.1, 10.2, and 10.3 complete

Reports:

- `test-artifacts/d3d12-final-regressions/REGRESSION_REPORT.md`: shared headless/artifact gates, 20/20 default-OpenGL passes, Vulkan coverage, and pristine-HEAD attribution for the pre-existing Vulkan probe mismatch.
- `test-artifacts/d3d12-final-soak/HARDENING_REPORT.md`: lifetime fixes, 40/40 repeated native tests, four clean clustered soak lanes, and 18/18 editor tests in both render-thread lanes.
- `test-artifacts/d3d12-final-perf/PERFORMANCE_REPORT.md`: cold/warm shader timing, root/PSO cache counts, tank CPU frame time, arena high-water marks, and none/LZ4 pak sizes.

Four lifetime issues found during hardening were fixed: game-thread resize racing live command recording, dirty resources reaching indexed draws, base render targets outliving derived retirement storage, and deferred resource releases running after device teardown. ASAN now passes the 557-check suite and threaded SDL soak. Tank acceptance remains 5/5 with exact selected sets and image parity. Lighting remains mean 0.0000/max 1/frac>8 0 versus current Vulkan after these changes.

`FURY_D3D12_STATS=1` now provides opt-in shader/cache/arena statistics. Commands are documented in `docs/D3D12.md`.

## Visual review: 10.5 complete

The user approved the native city, editor, tank cluster, and clustered-lighting captures on 2026-12-26. Evidence is in `test-artifacts/d3d12-visual-review/VISUAL_REVIEW.md`. The latest interactive editor is `test-artifacts/d3d12-runtime/bin/furye.exe`; `examples/furye.exe` is stale. Final acceptance uses `test-artifacts/d3d12-final-runtime/bin/`. Only the AMD Radeon 8060S adapter was reviewed; other adapters remain explicitly unverified.

## Performance resolution: city local shadows

The city local-shadow blocker is resolved. `InstancedMeshStreamer` now caches exact-content instance-matrix buffers across submeshes, lights, and cube faces, with changed-content updates and four-frame pruning. This removes the repeated dynamic-buffer replacement that dominated D3D12 shadow recording.

Supporting changes:

- Opaque depth shaders skip descriptor fallback/setup when their reflected layouts contain no descriptor tables.
- PSO lookup has a bounded same-module fast path and cached root-layout keys; the content-based global cache remains bounded across reloads.
- Native PSO, root-signature, topology, and CBV validation avoid redundant work. Attachment views remain rebound per draw because cube faces can change between draws.
- `OnNativeCommandListReset` restores cached binding and target state after readback, mip generation, and blits.
- Production runs leave D3D12/DXGI validation and forced DRED disabled. `FURY_D3D12_DEBUG_LAYER=1` opts into both for validation acceptance.

Final clean city result on the AMD Radeon 8060S: **56.1103 ms average frame CPU and 38.8211 ms last-frame CPU**, render thread on, same 14279 draws. The initial result was 348.645 ms average and 325.048 ms in `pass_light`. Both validation-enabled 557-check command lanes pass with zero validation errors, and HDR-off/on images match the approved D3D12 baselines exactly.

Evidence: `test-artifacts/d3d12-shadow-opt/final-city120-rt1.log`, `final-command{,-forced}-report.txt`, `fixed-feature-hdr-{off,on}.png`, and `INVESTIGATION.md`. The warmed Tracy trace identifies `InstancedMeshStreamer::DrawInstanced` at 687 us per call before reuse.

## Remaining tasks: 0

All tasks are complete. The full isolated pak pipeline passes, including the compiler-free engine scene boot, all four consumer phases, and both negative controls. Task 10.8 cleanup is complete; maintained command-state, selection, shader, and pak acceptance coverage remains runnable. Final evidence is in `test-artifacts/d3d12-shadow-opt/FINAL_ACCEPTANCE.md` and `test-artifacts/d3d12-shadow-opt/isolated-pak/summary.json`.

Task 10.4 is complete: the clean final build passes both 557-check lanes, indirect smoke, and the 16385-record two-chunk case. Reports are `test-artifacts/d3d12-final-perf/final-command{,-forced}-report.txt` and `final-indirect{,-split}-smoke.log`.

The isolated pak command was declined by the user and remains pending; do not treat it as a failure or as completed evidence. Do not proceed to 10.6 until the performance blocker is resolved.

## Build and acceptance commands

Configure/build:

```sh
cmd.exe //c 'D:\git\fury3d\test-artifacts\d3d12-task51-msvc.cmd' \
  cmake -S D:/git/fury3d/engine -B D:/git/fury3d/build-d3d12-spike \
    -G "Visual Studio 18 2026" -A x64 \
    -DFURY_RHI_D3D12=ON -DFURY_WITH_DXC=ON \
    -DFURY_RUNTIME_OUTPUT_DIR="D:/git/fury3d/test-artifacts/d3d12-runtime/bin"

cmd.exe //c 'D:\git\fury3d\test-artifacts\d3d12-task51-msvc.cmd' \
  cmake --build D:/git/fury3d/build-d3d12-spike --config Release \
    --target fury furye furye-cli furye-ui-tests d3d12_command_state_tests -- -m
```

Command-state:

```sh
FURY_D3D12_DEBUG_LAYER=1 \
D:/git/fury3d/test-artifacts/d3d12-runtime/bin/d3d12_command_state_tests.exe \
  D:/git/fury3d/test-artifacts/d3d12-command-state-report.txt
```

Indirect smoke:

```sh
cd /d/git/fury3d/examples
../test-artifacts/d3d12-runtime/bin/fury.exe d3d12-indirect-smoke
FURY_INDIRECT_SMOKE_CAPACITY=16385 \
  ../test-artifacts/d3d12-runtime/bin/fury.exe d3d12-indirect-smoke
```

Tank cluster:

```sh
D:/git/fury3d/test-artifacts/python-render-env/Scripts/python.exe -I tests/run.py run \
  --filter render_cluster_lod_d3d12 \
  --fury D:/git/fury3d/test-artifacts/d3d12-runtime/bin/fury.exe \
  --artifacts D:/git/fury3d/test-artifacts/d3d12-cluster-lod-final
```

## Final checks

- `git diff --check` passes (apart from the existing CRLF warning for `SunLight.glsl`).
- Current-source retention-deduplication reports `test-artifacts/d3d12-final-perf/retention-{normal,forced}-report.txt` both pass 557 checks with zero validation errors.
- No commits were created.
- Verification artifacts and isolated build directories under `test-artifacts/` and `build-*` are ignored and must not be committed.
