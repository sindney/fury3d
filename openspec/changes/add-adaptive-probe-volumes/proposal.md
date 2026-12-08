## Why

The engine has direct lighting, shadows, and atmosphere, but no baked spatial diffuse GI for interiors or dynamic receivers. A Unity-style Adaptive Probe Volume would add automatic geometry-adaptive probe placement and stable per-pixel indirect lighting, while separately baked sky occlusion would let time-of-day changes relight the scene without another GI bake.

## What Changes

- Add an `AdaptiveProbeVolume` scene component with configurable bounds, minimum/maximum probe spacing, bake quality, normal bias, and sky-occlusion settings. Automatically place 4x4x4-probe bricks from static scene geometry, with finer spacing near detailed surfaces and coarse-to-fine seam handling.
- Add a deterministic CPU baking pipeline that snapshots full-detail static geometry and materials, builds a ray-tracing acceleration structure, and bakes RGB L2 spherical-harmonic diffuse indirect lighting with configurable samples and bounce count. Static sky radiance is kept separate from this dataset so it cannot be double-counted at runtime.
- Bake per-probe validity and directional L2 sky visibility. Add neighbor dilation, validity-aware eight-probe interpolation, and configurable normal-offset retry sampling to reduce inside-wall probes and interior/exterior light leaks.
- Store placement, brick indirection, SH lighting, validity, sky visibility, settings, and source fingerprints in a versioned probe-volume asset referenced by the scene. Loading a scene must not require a bake or a GPU; stale or incompatible assets must produce an explicit diagnostic and a safe lighting fallback.
- Extend the HDR deferred PBR path so supported opaque static and dynamic receivers evaluate baked diffuse GI per pixel. Direct, indirect-cluster, and visibility-buffer geometry paths shall converge on the same probe-lit deferred shading; the existing LDR Lambert path remains unchanged.
- Export an L2 ambient sky probe from `SkyAtmosphere` and combine it at runtime with baked sky visibility. Time-of-day, sky color, and ambient intensity changes shall update sky diffuse lighting without rebaking the static indirect dataset.
- Add editor placement preview, bake/cancel/progress controls, probe/brick/validity/sky-occlusion visualization, and stale-bake reporting. Add a headless `furye-cli bake-probes` workflow using the same baker.
- Include probe assets and new shaders in cook/package output, and add a maintained Sponza-based sample with reproducible bake settings and inspection cameras.
- Add focused SH, placement, interpolation, visibility, serialization, bake-determinism, cook/pak, render-thread, and image-comparison tests. Validate the merged streaming and visibility-buffer paths on macOS as part of integration testing.
- Leave specular/reflection GI, real-time GI updates, dynamic-geometry bounce lighting, individual probe editing, probe-brick streaming, lighting-scenario blending, and Delaunay tetrahedral runtime interpolation out of scope. Existing scenes without a probe volume retain their current lighting.

## Capabilities

### New Capabilities

- `adaptive-probe-volumes`: Automatic adaptive brick placement, offline SH diffuse and sky-visibility baking, versioned assets, per-pixel deferred sampling, leak mitigation, editor/headless workflows, debugging, and validation.

### Modified Capabilities

- `hdr-pipeline`: Add baked probe-volume diffuse indirect lighting to the HDR PBR pipeline without changing the no-volume fallback or LDR pipeline.
- `sky-atmosphere`: Provide the current ambient sky in a shared SH representation for runtime sky-occlusion evaluation during time-of-day changes.
- `furye-cli`: Add a headless probe-volume bake command with selection, output, quality, and failure-reporting behavior.
- `asset-cooking`: Discover, fingerprint, and package referenced probe-volume assets and probe sampling shaders.
- `showcase-scenes`: Add a reproducible Sponza probe-volume showcase and its validation entry points.

## Impact

- **Scene and assets:** component registration and serialization, scene dirty/stale state, canonical asset-path resolution, full-detail mesh access during baking, and a new versioned binary probe asset.
- **Baking:** static geometry/material/light snapshots, world-space transforms, CPU BVH ray traversal, deterministic sampling, SH projection, adaptive subdivision, validity/dilation, cancellation, and background-job lifecycle.
- **Rendering:** deferred pipeline descriptors and PBR shaders, GPU probe atlas/indirection resources, render-thread frame snapshots and lifetimes, dynamic sky ambient data, and OpenGL/Metal/Vulkan shader permutations.
- **Tools:** editor inspector and viewport debug drawing, `furye-cli`, headless Lua tests, screenshot comparisons, cook manifests, DDC inputs, and pak contents.
- **Samples and validation:** Sponza scene/project setup, bake and inspection scripts, macOS checks against streamed meshes/textures and visibility rendering, ASAN coverage, and native Windows validation where available.
- No new third-party runtime dependency is planned. The brick runtime uses the existing texture/RHI facilities; the PDF's tetrahedral interpolation is a reference for interpolation invariants, not a new Delaunay tessellation dependency.
