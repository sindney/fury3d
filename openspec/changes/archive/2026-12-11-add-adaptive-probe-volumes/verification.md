# Adaptive Probe Volumes verification

Date: 2026-12-07
Host: macOS arm64, Apple M4 Pro

## Native and headless suites

- `build/probe_volume_tests`: pass, including textured UV/bilinear/wrap/sRGB sampling.
- Normal CTest: 27 pass, 2 expected MoltenVK indirect skips, 0 fail. This includes OpenGL, Metal, and Vulkan SH9/probe-sampling goldens.
- Headless manifest: 38 pass, 1 expected `ui_saved_scene_verify` skip, 1 pre-existing `pak_scene_load_pak` failure. The failure is the baseline's manifest expectation of 10 textures versus the local pak's 11; the same case passes with expectation 11.
- Direct asset/CLI/streaming/Sponza semantic/probe-pak regressions: pass. Low/full-residency bake hashes match, CLI and in-process hashes match, cancellation preserves the old asset, corrupt assets fail closed, and isolated pak assets are valid/current with no loose APV dependency.
- ASAN CTest: 27 pass, 2 expected MoltenVK indirect skips, 0 fail, including all backend SH9/probe-sampling goldens and Metal visibility/indirect execution checks.
- ASAN native `probe_volume_tests`: pass with `detect_leaks=0` (macOS does not support the leak detector).

## Focused shader and receiver fixtures

`fury probe-volume-smoke` passes on OpenGL, Metal, and Vulkan. It covers exact probe positions (including the maximum volume boundary), trilinear partition of unity, invalid and all-invalid cells, valid-weight renormalization, thin-wall normal retries, coarse/fine transitions and level debug output, and outside-bounds discard. Readback tolerance is 2.5/255 per channel.

The maintained feature-scene A/B suite passes on Metal. Static/dynamic, moved static/dynamic, overlap-priority, and stable-order-tie comparisons use mean absolute error <= 0.1, fraction of channel deltas above 8 <= 0.0001, and PSNR >= 50 dB. The final Metal run reported:

- Static/dynamic: PSNR 73.10 dB.
- Moved static/dynamic: PSNR 80.54 dB.
- Overlap priority: PSNR 83.47 dB.
- Stable tie: PSNR 70.44 dB.
- Dynamic movement changed output by mean absolute 6.37 levels without changing the asset hash.

## Sponza bake and package

Final settings: 100/900 cm min/max spacing, 64 samples, 2 bounces, 1 dilation iteration, 25 cm normal bias, sky occlusion enabled.

- 678 bricks, 20,674 unique probes, 2,173 original invalid probes.
- Atlas bytes: 3,594,240. Indirection bytes: 6,160. Total: 3,600,400.
- Bake time: 9.83 s with 12 jobs, 16.82 s with 4 jobs.
- Identical content SHA-1 on both worker counts: `12cbb9dc69d895476f7651dd6729af5f125a3b84`.
- Cook records that hash with `stale=false`. The isolated pak boots without loose project assets and includes the probe/ambient shader variants.

The capture runner asserts non-black initialized output, one hash across all scenarios, and zero volume-upload fallbacks. It also verifies that disabling only live sky occlusion changes output (7.43 mean absolute levels on Metal) without changing the asset hash. The component setting, not the baked flag, drives the current frame; rebaking is only required when sky visibility data is absent.

The revised editor test passes with the `Change` asset picker, Bake tooltip, and viewport `GI` debug submenu. Hash and counts are no longer standalone inspector labels, and debug changes remain non-persistent. It uses minimum mean absolute deltas of 0.001 for probe on/off and 0.01 for noon/sunset, not cross-backend pixel identity. Values below are mean absolute 0-255 channel deltas.

| Backend / mode | Open on/off | Covered on/off | Noon/sunset | Probe CPU submit |
| --- | ---: | ---: | ---: | ---: |
| Metal, render thread on | 4.01 | 7.84 | 8.21 | 0.028-0.031 ms |
| Metal, render thread off | 0.87 | 5.35 | 8.18 | 0.029-0.038 ms |
| OpenGL, render thread on | 19.16 | 3.39 | 1.02 | 0.018-0.026 ms |
| Vulkan/MoltenVK, render thread on | 12.74 | 5.76 | 8.21 | 0.030-0.043 ms |

Probe CPU submit is the measured `DrawProbeVolumes` command-submission cost, not a GPU timestamp. All captured frames report zero volume-upload fallbacks. The 2,173 original invalid probes and the direct all-invalid/outside-bounds shader discards are reported separately; there is no per-pixel GPU fallback counter.

## GI debug overlay performance (11.6)

On 2026-12-10, the Sponza overview ran at 1280×720 on the Apple M4 Pro with the render thread enabled. The comparison starts with the instancing-only implementation. A process sample of Probe SH identified per-frame SH evaluation, probe packet construction, and instance packing. The finished path retains the baked asset generation in the packet and uploads brick lines and colored sphere instances once per generation and mode. The same buffers are reused during camera movement and when switching back to a previously viewed mode.

The benchmark cycled through the modes in one process, with 60 warm-up frames and 240 timed frames per mode. CPU time is process time summed across threads. Wall time measures the frame interval. Both are in milliseconds per frame.

| Debug view | OpenGL CPU before → after | OpenGL wall before → after | Metal CPU before → after | Metal wall before → after | Overlay draws |
| --- | ---: | ---: | ---: | ---: | ---: |
| Off | 5.29 → 5.53 | 2.47 → 2.59 | 9.24 → 9.37 | 9.94 → 9.96 | 0 |
| Bricks | 7.36 → 5.61 | 3.85 → 2.61 | 5.29 → 4.23 | 8.33 → 8.33 | 2 |
| Probe SH | 10.00 → 2.56 | 5.93 → 2.27 | 11.13 → 4.27 | 8.33 → 8.33 | 1 |
| Original Validity | 7.33 → 2.52 | 5.64 → 2.21 | 9.13 → 4.29 | 8.33 → 8.33 | 1 |
| Dilated Validity | 7.94 → 2.50 | 5.61 → 2.21 | 9.24 → 4.24 | 8.33 → 8.34 | 1 |
| Sky Visibility | 8.89 → 2.51 | 5.71 → 2.22 | 10.23 → 4.32 | 8.33 → 8.33 | 1 |

Before instancing, the Sponza point views issued 20,674 overlay draws. The one-draw result is for one active volume. The Sponza asset has 11,552 probes whose baked diffuse SH evaluated toward +Y is zero in all channels, so black markers are expected in Probe SH. Original Validity reads the original validity flag, and Dilated Validity also checks for populated SH coefficients.

The runtime captures cover Off and modes 5–9 on all three backends. For each OpenGL and Metal before/after pair, fewer than 0.85% of pixels differed by more than 8 levels in any 8-bit RGB channel. Vulkan needed an explicit backbuffer bind after postprocessing for the runtime overlays to appear. The capture sheets, original PNGs, timing logs, and Lua harnesses are in `/tmp/gi_bench/final/`.

The final runtime, editor, and UI-test targets build. CTest reports 27 passes and the two expected MoltenVK indirect skips. The Metal `adaptive_probe_volume` and `adaptive_probe_resize` editor tests passed with the render thread enabled and disabled. A separate 240-frame Sponza run also passed in both Metal thread configurations while cycling modes, switching cameras, and reloading the baked asset.

## Viewport X-Ray

The top-level Debug Views toggle defaults to off. The 3D overlays use scene depth, and X-Ray shows their hidden parts through geometry. The Metal standalone debug pass binds the final viewport so probe and brick markers align with the scene.

Sponza overview captures on OpenGL, Metal, and Vulkan confirmed occlusion and X-Ray for Bricks and Original Validity. Metal captures also confirmed the toggle for mesh bounds and the grid. The `adaptive_probe` editor tests passed with the Metal render thread enabled and disabled, including checks for the toggle's default and its independence from the selected GI mode and scene dirty state. CTest reported 27 passes and the two expected MoltenVK indirect skips. The macOS capture sheet is at `/tmp/fury-debug-xray/xray-comparison.jpg`.

## Lifetime and ASAN

- Normal Metal replacement/toggle/resize soak: pass.
- ASAN Metal render-thread-on and render-thread-off replacement/toggle/resize soaks: pass with `detect_leaks=0:abort_on_error=1`.
- ASAN headless manifest: 38 pass, 1 expected skip, and only the same pre-existing 10-vs-11 pak texture expectation mismatch as the normal lane.
- ASAN isolated probe pak: valid/current generations, no loose APV dependency, no sanitizer errors.
- Revised editor UI and live sky-toggle Metal captures also pass under ASAN with the same options.
- Rapid selected-GI dock-splitter dragging (120 alternating drags) reproduces a threaded `objc_retain` failure in Metal ImGui rendering when viewport textures are replaced. GUI snapshots now retain their referenced viewport textures until rendering completes. The same stress passes three times under ASAN with render thread enabled and also passes in the normal build; the focused APV editor workflow remains green.

## Native Windows validation

On 2026-12-11, the Release runtime, editor, CLI, UI-test, and native-test targets built on Windows 11 x64 with MSVC. Native CTest reports 24/24 passes, including OpenGL and Vulkan SH9, probe sampling, visibility, and indirect checks. The OpenGL fine-seam fixture exposed a driver-sensitive brick-origin expression; the simplified equivalent expression passes on both backends.

- Native Sponza bakes with 4 and 12 workers produce identical content SHA-1 `8619590c04bf09e7bc039aa9b7c4332e767c2829`: 678 bricks, 20,674 probes, 2,135 original invalid probes, 3.62 s and 2.06 s respectively. The checked-in macOS bake reports light-fingerprint staleness on Windows; the native rebake cooks with `stale=false`.
- Vulkan `adaptive_probe_volume` and `adaptive_probe_resize` editor tests pass with the render thread disabled and enabled. The Vulkan validation layer emits its external `windows_read_data_files_in_registry` warning; no probe validation error occurs.
- The real **GI -> Original Validity** viewport captures confirm scene occlusion with X-Ray off and hidden probes with X-Ray on. The off/on mean absolute delta is 7.041 levels and the captures are pixel-identical across render-thread modes.
- Sponza captures use frame 120 because frame 40 can precede material residency on this host. Both render-thread modes then produce pixel-identical results. Open on/off, covered on/off, sky-toggle, and noon/sunset mean absolute deltas are 4.530, 6.386, 8.567, and 8.456 levels. Every scenario uses the checked-in asset hash `12cbb9dc69d895476f7651dd6729af5f125a3b84` and zero upload fallbacks.
- Focused static/dynamic, moved-receiver, and overlap checks pass on native Vulkan and OpenGL. The controlled receiver is a dedicated untextured cube; Windows comparisons allow at most 0.05% of pixels above 8 levels while retaining mean absolute error <= 0.1 and PSNR >= 50 dB.
- The native bake packages with 27 texture DDC hits and 283 shader DDC hits on recook. The isolated pak passes current-asset/count checks without loose project files or a host DDC, boots on Vulkan, and renders the pinned open-camera probe-lit view.
- Review artifacts are under `test-artifacts/apv-windows/`, including `sponza-vk-rt1-settled/review-contact-sheet.png`, focused captures, UI JUnit files, the isolated pak, and `ui-final-rt1/captures/adaptive_probe_resize_0000.png` / `adaptive_probe_resize_0001.png` for X-Ray off/on.
- The user approved the Sponza open/covered/thin-wall/noon/sunset and X-Ray captures on 2026-12-11.

## Remaining limitations

- Cross-platform light fingerprints can require a native rebake before cook; worker-count determinism is validated on each host.
- CPU diffuse-texture baking requires uncompressed source images; the maintained Sponza source uses supported JPEG/PNG files. Cooked BCn inputs are rejected with an explicit error instead of being sampled incorrectly.
- The quality fallback uses the existing ambient term when no valid probes remain; a separate coarser-brick fallback is not claimed.
- Sky relighting updates only the ambient-sky/visibility product. Directional and punctual bounce data remains from the original bake and requires a rebake after those lights change.
