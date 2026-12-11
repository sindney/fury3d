# Sponza adaptive probe volumes

This project demonstrates baked diffuse indirect lighting, directional sky visibility, and sky-only time-of-day relighting on the canonical Sponza scene. It is separate from the tank/feature and island showcases.

## Source and generated content

The source is `Projects/samples/sponza/Sponza.bin` (262,267 triangles, 103 submeshes). Do not replace it with a second authored model. `setup_sponza_gi.lua` merges that scene once, configures HDR PBR, CSM shadows, direct lights, atmosphere, an `AdaptiveProbeVolume`, static/dynamic receiver cubes, and named inspection cameras. Saving generates `sponza_gi.bin` and sibling texture copies from the canonical files; those are reproducible outputs, not independent source assets.

The saved probe settings are 100 cm minimum spacing, 900 cm maximum spacing, 64 ray samples, 2 bounces, one dilation iteration, 25 cm normal bias, and sky occlusion enabled. The baker uses full LOD0 geometry and deterministic CPU sampling of the uncompressed diffuse textures, including UV interpolation, bilinear filtering, wrap modes, and sRGB-to-linear conversion. Alpha-tested, transparent, animated, dynamic, and wind-deformed content is excluded.

Run all commands from `examples/` unless noted otherwise.

## Regenerate and bake

```bash
./fury exec Projects/samples/sponza/Sponza.bin Projects/sponza_gi/setup_sponza_gi.lua
./furye-cli bake-probes Projects/sponza_gi/sponza_gi.bin \
  --volume GI --samples 64 --bounces 2 --jobs 12
```

The asset is written to `Projects/sponza_gi/ProbeVolumes/gi.apv`. It is rebuildable content at a stable scene-relative path; Save As does not implicitly copy this sidecar to another project.

Current bake measurements:

| Metric | Value |
| --- | ---: |
| Bricks | 678 |
| Unique probes | 20,674 |
| Invalid original probes | 2,173 |
| Atlas memory | 3,594,240 bytes |
| Indirection memory | 6,160 bytes |
| Total GPU probe memory | 3,600,400 bytes |
| Bake time, 12 jobs | 9.83 s |
| Content SHA-1 | `12cbb9dc69d895476f7651dd6729af5f125a3b84` |

Timing and worker count are not serialized. To check deterministic output with a different worker count:

```bash
./furye-cli bake-probes Projects/sponza_gi/sponza_gi.bin \
  --volume GI --samples 64 --bounces 2 --jobs 4 \
  --output /tmp/sponza_gi_repeat.apv
```

## Semantic and render scenarios

```bash
./fury exec Projects/sponza_gi/sponza_gi.bin ../tests/lua/probe_sponza_semantic.lua
./fury Projects/sponza_gi/SponzaGI.lua open on noon --rhi=metal \
  --screenshot /tmp/sponza_open_on.png --screenshot-frame 120
./fury Projects/sponza_gi/SponzaGI.lua open off noon --rhi=metal \
  --screenshot /tmp/sponza_open_off.png --screenshot-frame 120
```

Scenario names are `open`, `overview`, `covered`, `seam`, `thin_wall`, and `receivers`. Modes are `on`, `off`, `no_sky`, `level`, `validity`, `retry`, `weight`, `bricks`, `probe_sh`, `original_validity`, `dilated`, and `sky`. `no_sky` keeps the volume enabled but disables live sky occlusion without changing the baked asset. Capture after at least 120 frames so texture upload and ambient-SH generation have settled.

From the repository root, the complete semantic capture matrix runs with:

```bash
python3 -I tests/probe_sponza_render.py --backend metal \
  --render-thread 1 --artifacts /tmp/fury-apv-sponza
```

This runner requires Pillow. It checks non-black initialized captures, semantic hashes, probe on/off changes, receiver and debug scenarios, and noon/sunset differences. Use `--render-thread 0` for the single-thread comparison. Sponza's 103 submeshes do not make it an eligible visibility-buffer activation fixture; the small cluster/tank tests cover that path.

## Noon and sunset

In the editor, the probe asset reference uses the `Change` picker. Brick/probe/invalid counts and the content hash are in the `Bake` button tooltip. Debug visualization is under the viewport debug dropdown's `GI` submenu rather than in the component inspector.

## Noon and sunset

```bash
./fury Projects/sponza_gi/SponzaGI.lua covered on noon --rhi=metal \
  --screenshot /tmp/sponza_noon.png --screenshot-frame 120
./fury Projects/sponza_gi/SponzaGI.lua covered on sunset --rhi=metal \
  --screenshot /tmp/sponza_sunset.png --screenshot-frame 120
```

Both captures use the same `.apv` hash. This is **sky-occlusion-only relighting**: the current ambient sky SH is combined with baked directional sky visibility. Static directional and punctual bounce lighting remains the noon bake. Changing sun or punctual lights requires a rebake for fully updated indirect lighting and is not real-time GI.

## Stale assets and rebaking

Geometry, eligible transforms, diffuse/emissive materials, baked lights, placement, and quality changes mark the asset stale. A valid stale asset can still render with an explicit stale diagnostic; missing, corrupt, or unsupported assets disable only probe lighting and use the established ambient fallback. Camera and debug-view changes do not mark the asset stale. Rebake with the same CLI command after relevant edits.

## Cook and package

```bash
./furye-cli cook Projects/sponza_gi/sponza_gi.bin --rhi opengl,metal
./furye-cli package Projects/sponza_gi/sponza_gi.bin \
  --rhi opengl,metal --output /tmp/sponza_gi.pak
./fury /tmp/sponza_gi.pak --rhi=metal
```

Cook validates the `.apv` header, payload hash, schema/baker versions, and source fingerprints, and records the content hash in the manifest. Package stores the same scene-relative asset path and the active probe/ambient shader variants. Probe assets are not generated during cook or package. A missing or corrupt payload fails without leaving a partial pak.
