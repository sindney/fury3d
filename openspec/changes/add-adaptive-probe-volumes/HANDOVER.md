# Adaptive Probe Volumes handover

Date: 2026-12-07
Branch: master (uncommitted work)
OpenSpec change: `add-adaptive-probe-volumes`

## Status

50/52 tasks complete. The open tasks are 11.5 (user visual review/final review) and 11.6 (GI debug-view performance). Native Windows acceptance is recorded separately under 11.4 because no Windows host is available. Do not archive until the user accepts the Sponza captures, debug-view performance is addressed, and native Windows is either validated or explicitly accepted as outstanding.

See `verification.md` in this directory for commands, metrics, tolerances, ASAN results, and remaining limitations. Strict OpenSpec validation passes.

## Final Sponza result

- Scene: `examples/Projects/sponza_gi/sponza_gi.bin`.
- Setup: `examples/Projects/sponza_gi/setup_sponza_gi.lua` merges `Projects/samples/sponza/Sponza.bin` once. Saving regenerates the derived scene and sibling texture copies.
- Scenario launcher: `examples/Projects/sponza_gi/SponzaGI.lua`.
- Probe asset: `examples/Projects/sponza_gi/ProbeVolumes/gi.apv`.
- 678 bricks, 20,674 unique probes, 2,173 original invalid probes.
- 3,594,240 atlas bytes and 6,160 indirection bytes.
- Content SHA-1: `12cbb9dc69d895476f7651dd6729af5f125a3b84`.
- Identical hash with 4 and 12 bake workers. Bakes took 16.82 s and 9.83 s respectively.

## Validation summary

- Normal and ASAN CTest: 27 pass, 2 expected MoltenVK skips, 0 fail.
- Normal and ASAN headless lanes: 38 pass, 1 expected skip, and only the baseline's pre-existing 10-vs-11 `pak_scene_load_pak` texture-count mismatch. That case passes with expectation 11.
- Probe shader goldens pass on OpenGL, Metal, and Vulkan.
- Sponza capture matrix passes on OpenGL, Metal, and Vulkan with render thread enabled, and on Metal with it disabled. All use the same asset hash and zero volume-upload fallbacks.
- Focused static/dynamic, overlap, editor UI, streaming, CLI, cook, isolated pak, and replacement/toggle/resize scenarios pass. The revised `Change` asset picker, Bake tooltip, viewport `GI` submenu, and live sky-occlusion toggle are covered and also pass under ASAN.
- ASAN replacement/toggle/resize passes in both render-thread modes with `detect_leaks=0:abort_on_error=1`; macOS does not support ASAN leak detection. Rapid inspector splitter dragging also passes after retaining viewport textures inside GUI snapshots.
- 11.6 is open for the reported GI Probe SH/validity/sky-visibility debug-view slowdown. Measure and optimize per-frame lookup, upload, and draw overhead with correctness captures.

## Review artifacts

- Contact sheet: `/tmp/fury-apv-sponza-review.png`.
- Final Metal metrics and captures: `/tmp/fury-apv-final-metrics-metal-rt1/`.
- OpenGL metrics: `/tmp/fury-apv-final-metrics-gl/`.
- Vulkan metrics: `/tmp/fury-apv-final-metrics-vk/`.
- Metal single-thread metrics: `/tmp/fury-apv-final-metrics-metal-rt0/`.
- Final isolated pak: `/tmp/fury-apv-sponza-final.pak` and `/tmp/fury-apv-sponza-final-pak.log`.

Ask the user to review open/covered on-off, the thin-wall retry view, and noon/sunset. Sunset is sky-occlusion-only relighting; directional and punctual bounce data remains from the noon bake.

## Limitations

- CPU diffuse-texture baking requires uncompressed source images. Cooked BCn input is rejected explicitly rather than sampled incorrectly.
- All-invalid/outside-bounds sampling uses the established ambient fallback; no separate coarser-brick fallback is claimed.
- The custom controlled render fixture is only for `--render-thread=0`; maintained feature/Sponza scenes cover threaded comparisons.
- Native Windows build/bake/render/pak validation remains host-specific acceptance work. MoltenVK is not Windows evidence.

## Working tree

Implementation is on `feature/adaptive-probe-volumes` for Windows handoff. The derived Sponza scene, generated sibling textures, and rebuildable APV are retained. Temporary probe outputs under `examples/Projects/feature/ProbeVolumes/` were removed. `git diff --check` passes. Final editor and UI-test binaries build, and the focused `adaptive_probe_volume` editor UI test passes.
