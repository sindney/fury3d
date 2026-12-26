# asset-cooking

## Purpose

The cook step of the cook/package pipeline: discovering cookable assets from a scene file, mapping each texture to a block-compressed format by usage and cook target, compressing through the vendored KTX-Software `ktx` CLI with mipmaps, caching cooked output in a content-keyed Derived Data Cache, and emitting the cook manifest the package step consumes.

## Requirements

### Requirement: The cook step SHALL discover cookable assets from a scene file

The cook command SHALL accept a scene file (`.json` or `.bin`), load it, and enumerate every referenced asset that requires cooking. Textures SHALL be collected from the scene's texture registry (the path-keyed `EntityManager` entries, i.e. every unique canonical texture path the scene references). Non-texture assets (meshes, audio, scripts, shader files) SHALL be collected as passthrough assets that need no cooking. Assets that fail to resolve on disk SHALL be reported by path and SHALL NOT silently be skipped from the report.

#### Scenario: Cook enumerates scene textures

- **WHEN** `furye-cli cook scene.bin` runs against a scene referencing `TerrainIsland/snow.png`, `TerrainIsland/rock.png` and one mesh
- **THEN** the cook report lists exactly the two unique texture paths as cookable
- **AND** the mesh is listed as passthrough (no cooking)

#### Scenario: Duplicate references cook once

- **WHEN** a scene references the same texture path from multiple materials
- **THEN** the texture is cooked exactly once

#### Scenario: Missing source asset is reported

- **WHEN** a scene references `textures/gone.png` and the file does not exist on disk
- **THEN** the cook report names `textures/gone.png` as unresolved
- **AND** the cook command exits with a non-zero code

### Requirement: Cook SHALL map each texture to a block-compressed format by usage and cook target

Cook SHALL accept a `--texture-target` option with values `legacy`, `modern`, and `web`. The format mapping SHALL be:

| Texture usage | `legacy` target | `modern` target | `web` target |
| --- | --- | --- | --- |
| Color, no alpha | BC1 | BC7 | uncompressed RGBA8 |
| Color + alpha | DXT5 (BC3) | BC7 | uncompressed RGBA8 |
| Normal map | BC5 | BC5 | uncompressed RGBA8 |
| HDR | uncompressed HDR | uncompressed HDR (BC6H blocked on tool support) | uncompressed RGBA16F |

Texture usage SHALL be derived from the texture's cook settings (sRGB flag, normal-map flag, HDR source format). When the host is macOS, the default native target SHALL be `legacy` (macOS GL caps at 4.1 with no BPTC support); on other native hosts the default SHALL be `modern`. An explicit `--texture-target` always overrides the host default. The `web` target SHALL produce mip-complete KTX2 with no whole-file supercompression and no optional GPU compression-feature requirement. The runtime KTX2 loader SHALL accept the emitted uncompressed vkFormats and upload their level bytes with correct WebGPU row alignment.

#### Scenario: Legacy mapping on macOS by default

- **WHEN** a native cook runs on macOS without `--texture-target`
- **THEN** a color texture with alpha cooks to DXT5
- **AND** a normal map cooks to BC5

#### Scenario: Modern mapping when requested

- **WHEN** cook runs with `--texture-target modern`
- **THEN** a color texture with alpha cooks to BC7
- **AND** an HDR texture passes through uncompressed (BC6H requires a toolchain with uastc-hdr support)

#### Scenario: Web mapping is portable

- **WHEN** cook runs with `--texture-target web`
- **THEN** color/normal outputs are uncompressed KTX2 RGBA8 with full mips and HDR output is RGBA16F
- **AND** the manifest records `web`

#### Scenario: Explicit native target overrides host default

- **WHEN** cook runs on macOS with `--texture-target modern`
- **THEN** the modern mapping is used (the user accepts the pak will not render compressed textures on macOS GL)

### Requirement: Cook SHALL compress textures through the KTX-Software `ktx` CLI with mipmaps

Cook SHALL invoke the `ktx` CLI for each texture needing compression: `ktx create --generate-mipmap` to build a full mip chain, `ktx encode --codec uastc` (LDR) or `uastc-hdr-4x4` (HDR), then `ktx transcode --target <bcn>` to land the codec matching the format mapping (BC1/BC3/BC5/BC7, BC6H-unsigned for HDR). The cooked artifact SHALL be a plain KTX2 file with an unsupercompressed BCn payload. The tool path SHALL be resolvable with a clear error when absent. A compression failure at any pipeline stage SHALL fail the cook with the tool's output included in the error.

#### Scenario: KTX2 output with mip chain

- **WHEN** cook compresses a 1024x1024 color texture to BC7
- **THEN** the cooked artifact is a valid `.ktx2` file whose vkFormat is BC7, whose supercompression scheme is none, and which contains mip levels down to 1x1

#### Scenario: Missing tool produces actionable error

- **WHEN** the `ktx` binary cannot be found at the resolved path
- **THEN** cook exits non-zero with a message naming the expected tool path and how to configure it

### Requirement: The repo SHALL vendor the `ktx` CLI and CMake SHALL stage it next to the binaries

The pinned `ktx` CLI runtime files (`FURY_KTX_VERSION`) SHALL be committed under the third-party tree per platform (`engine/ThirdParty/KTX-Software/<version>/<platform>/`), extracted once from the official KTX-Software release - including any dylib/shared-library dependencies the exe needs (on macOS: `ktx` + `libktx.4.dylib`). Small payloads (a few MB) SHALL be committed as-is without git LFS; a platform payload that is much bigger SHALL use LFS instead. CMake SHALL copy the host platform's tool files next to `furye-cli` at build time so cook finds them beside the running binary. `FURY_KTX_CLI` (env/config) SHALL override tool resolution entirely. The pinned version string SHALL be part of DDC keys so a version bump recooks. The repo SHALL NOT build KTX-Software from source; if the vendored `ktx` fails during implementation, the fallback is a vendored basis_universal `basisu` source build, and that switch SHALL be raised with the user before being made.

#### Scenario: Build stages the tool next to furye-cli

- **WHEN** the project builds `furye-cli` on a platform with a committed tool set
- **THEN** the `ktx` binary (and its shared libraries) sit next to `furye-cli` in the output directory
- **AND** `ktx --version` runs successfully from that location

#### Scenario: Env override wins over the vendored binary

- **WHEN** `FURY_KTX_CLI` points at a user-supplied `ktx` binary
- **THEN** cook uses that binary regardless of the vendored one

#### Scenario: Tool version bump recooks

- **WHEN** `FURY_KTX_VERSION` is bumped and new binaries committed
- **THEN** DDC keys change and the next cook repopulates the cache

### Requirement: Cook SHALL cache cooked output in a Derived Data Cache (DDC) keyed by content and settings

Cook SHALL compute a DDC key as a hash over: a namespaced type prefix (`TEX_` for textures, `SHADER_` for shaders), the source file's content hash, the cook settings (for textures: usage flags, target format; for shaders: backend, define set, compiler version, and the shader master version constant), and the cooker/tool version string. The DDC SHALL live in a `DDC/` folder next to the executing binary (overridable via option/env). DDC entries SHALL be stored in hash-prefix subfolders (`DDC/<hex[0:2]>/<hex[2:4]>/<full-hash>.<ext>`) so no folder holds a large number of files. On a DDC hit the cached artifact SHALL be reused without invoking the compressor/compiler; on a miss cook SHALL produce and then write the entry. A change to source content, settings, type prefix, or tool version SHALL produce a different key and therefore a recook. Existing `TEXTURE`-tagged entries are orphaned by the `TEX_` rename and simply recook once.

#### Scenario: Second cook is a cache hit

- **WHEN** cook runs twice against the same unchanged scene
- **THEN** the second run performs no `ktx` or shader-compiler invocations
- **AND** reports all assets as DDC hits

#### Scenario: Editing a texture invalidates its entry only

- **WHEN** one source texture file changes between two cooks
- **THEN** only that texture is recompressed
- **AND** all other assets are DDC hits

#### Scenario: Switching cook target recooks

- **WHEN** cook runs with `--texture-target legacy` then `--texture-target modern`
- **THEN** the second run recompresses every texture (different keys) and stores separate DDC entries

#### Scenario: DDC folder uses hash-prefix subfolders

- **WHEN** a DDC entry with hex key `3fa9c1...` is written
- **THEN** the file lands at `DDC/3f/a9/3fa9c1....<ext>`

#### Scenario: Texture and shader entries do not collide

- **WHEN** a texture and a shader happen to hash identically in content and settings
- **THEN** their keys still differ because of the `TEX_` vs `SHADER_` prefix

### Requirement: Cook SHALL emit a cook manifest for the package step

Cook SHALL write a cook manifest (alongside the scene or at an explicit output path) mapping each canonical asset path to its cooked artifact: for textures the DDC file + format + mip count + dimensions, for passthrough assets the source file. The manifest SHALL record the cook target used. The package step SHALL consume this manifest rather than rediscovering assets.

#### Scenario: Manifest maps path to cooked artifact

- **WHEN** cook completes for a scene with two textures
- **THEN** the manifest contains an entry per canonical texture path pointing at the DDC `.ktx2`, its BC format, dimensions and mip count
- **AND** passthrough assets point at their source files

#### Scenario: Manifest records cook target

- **WHEN** cook completes with `--texture-target legacy`
- **THEN** the manifest records `legacy` as the cook target

### Requirement: Cook SHALL discover shaders from the scene's pipeline JSONs and cross-compile them per RHI backend

Cook SHALL enumerate the shader entries and their define permutations from the pipeline JSON referenced by the scene's render settings (plus the engine default pipeline) and SHALL cross-compile each supported (shader, permutation) for every backend in scope through the shader compiler interface. WebGPU discovery SHALL include the basic deferred/HDR set and runtime-created resources needed by the acceptance scenes, and SHALL explicitly omit compute, GPU cluster, indirect, and visibility permutations. D3D12 discovery SHALL include the native basic, compute, GPU cluster, and indirect sets, including required offscreen-orientation variants. D3D12 visibility permutations and backend-specific visibility artifacts SHALL NOT be emitted. Cross-compilation SHALL run headless (no GPU device). Compile failures and unsupported required shaders SHALL be reported by shader, permutation, and backend, and SHALL fail the cook.

#### Scenario: Cook emits per-backend shader blobs

- **WHEN** `furye-cli cook scene.bin` runs for a scene using the deferred pipeline
- **THEN** the cook report lists every supported pipeline shader entry with a compiled blob per in-scope backend (SPIR-V for vulkan, MSL source for metal, GLSL for opengl, WGSL for webgpu)

#### Scenario: Shader compile failure fails the cook

- **WHEN** a referenced basic-renderer shader fails to cross-compile for the WebGPU target
- **THEN** cook names the shader, permutation, and backend and exits non-zero

#### Scenario: Advanced exclusions are explicit

- **WHEN** a scene enables clustered compute lighting, GPU cluster, or visibility rendering and cooks for WebGPU
- **THEN** the report identifies those paths as unsupported runtime fallbacks and does not claim their permutations were cooked

### Requirement: Cook SHALL accept a `--rhi` option restricting which backends shaders are packed for

Cook and package SHALL accept `--rhi=<list>` (comma-separated subset of `opengl,vulkan,metal,webgpu,d3d12`). When omitted, shaders SHALL be cooked for all backends supported on the package target platform and enabled in the host tool build. The option SHALL NOT affect texture cooking. A WebGPU-only cook SHALL include the supported basic-renderer set and its documented exclusions. A D3D12-only cook SHALL include every native artifact and fallback variant required by the scene.

#### Scenario: Default cooks all native editor backends

- **WHEN** cook runs on a macOS host for a macOS package without `--rhi` and with WebGPU disabled
- **THEN** shader blobs for opengl, vulkan, and metal are produced

#### Scenario: Restricted to one backend

- **WHEN** cook runs with `--rhi webgpu`
- **THEN** only supported WGSL shader blobs and WebGPU reflection are produced and recorded in the manifest

#### Scenario: Restricted to D3D12

- **WHEN** cook runs with `--rhi d3d12`
- **THEN** only DXIL shader blobs and D3D12 reflection are produced and recorded in the manifest, including enabled native fallback variants

### Requirement: The cook manifest SHALL record per-backend shader artifacts

The manifest SHALL map each (shader, permutation) to its cooked blob per backend plus the reflection sidecar. The package step SHALL pack these blobs, and the runtime SHALL load the blob matching the active RHI backend.

#### Scenario: Manifest maps shader permutations to blobs

- **WHEN** cook completes with two backends in scope
- **THEN** the manifest contains, per shader permutation, one entry per backend pointing at the blob and reflection files

### Requirement: Import SHALL build and cache eligible cluster mesh payloads

Import SHALL enumerate every eligible static mesh and invoke the validated builder once per shared mesh after import/weld and before native save. Cluster DDC entries SHALL use a `CLOD_` namespace and a key covering the complete source content, build options, meshoptimizer/builder versions, and payload schema. Unchanged inputs SHALL reuse cached payloads without rebuilding; changed inputs or versions SHALL regenerate them. Cook SHALL validate and package the resulting mandatory payloads rather than generating missing payloads during normal operation.

#### Scenario: Second tank import is a cache hit

- **WHEN** an unchanged tank mesh is imported twice and its containing scene is cooked
- **THEN** the second import reuses the tank `.clod` artifact without invoking the builder
- **AND** cook packages the existing validated artifact without rebuilding it
- **AND** editing any render-relevant mesh stream or cluster option produces a different key and a rebuild on the next import

### Requirement: A temporary CLI SHALL migrate existing native assets

The migration CLI SHALL load existing native JSON/BIN scenes and meshes, generate and validate payloads for every eligible shared static mesh through the import builder, and save the resulting descriptors and native assets without embedding cluster arrays in scene JSON. Failed meshes SHALL be reported and SHALL NOT be treated as successfully migrated. Runtime SHALL NOT retain a separate cluster-free native compatibility path after migration.

#### Scenario: Existing tank scene is migrated once

- **WHEN** the CLI processes an existing native scene whose shared tank meshes have no cluster descriptors
- **THEN** it builds each eligible shared mesh once and writes the descriptor and `.clod` payload
- **AND** subsequent loads use the same mandatory-payload path as a freshly imported scene

### Requirement: Cook and package SHALL persist cluster payloads as first-class artifacts

The cook manifest SHALL add a `cluster_meshes` section mapping each cluster content key to its validated binary payload and schema metadata. Package SHALL include those artifacts in the pak, and runtime SHALL resolve them through `AssetBackend`. Embedded scene meshes SHALL remain associated with payloads by descriptor content key rather than requiring an external source-mesh filename.

#### Scenario: Packaged tank boots without source FBX or DDC

- **WHEN** a pak containing the tank scene and its `cluster_meshes` artifact is run with the source FBX and host DDC unavailable
- **THEN** the runtime loads the embedded mesh and matching cluster payload from the pak
- **AND** eligible instances render through the cluster path

### Requirement: Import, migration, and cook SHALL report incompatible or failed cluster data explicitly

Import and the temporary migration CLI SHALL report each eligible mesh that is unsupported, fails generation or validation, or cannot produce a payload, and SHALL NOT save it as a successfully migrated native asset. Cook SHALL report missing, stale, or corrupt mandatory payloads. It SHALL NOT silently omit a required cluster artifact or mutate the source scene. Validation failures and unresolved required outputs SHALL produce a nonzero import, migration, or cook result according to the existing error policy.

#### Scenario: Invalid cluster build fails visibly

- **WHEN** an eligible mesh fails monotonic-error validation during import, migration, or cook validation
- **THEN** the report names the mesh and failed invariant
- **AND** the invalid payload is not added to the DDC or manifest
- **AND** the operation returns a failure result rather than reporting complete success

### Requirement: Cook SHALL include cluster shader permutations for every requested backend

Shader discovery SHALL include cluster instance compaction, selection, culling, command generation, GBuffer, debug, and any per-draw-ID permutations required by the enabled pipeline. Every requested Vulkan, Metal, and D3D12 target SHALL receive headless-compiled backend artifacts and reflection metadata, including storage bindings and per-draw identity inputs. Metal-owned ICB conversion shaders and D3D12-owned indirect-record conversion kernels SHALL be versioned and packaged through each backend's resource mechanism.

#### Scenario: Packaged Vulkan and Metal run without source compilation

- **WHEN** a packaged build loads the cluster pipeline with `--rhi=vulkan` or `--rhi=metal`
- **THEN** all shared cluster compute, graphics, and debug permutations load from cooked artifacts
- **AND** Metal's native ICB encoder is available through its packaged backend resource
- **AND** no runtime GLSL-only dependency is required

#### Scenario: Packaged D3D12 runs without source compilation

- **WHEN** a packaged build loads the cluster pipeline with `--rhi=d3d12`
- **THEN** all shared cluster compute, graphics, debug, and D3D12 conversion permutations load from cooked artifacts
- **AND** the D3D12 indirect-record conversion kernel is available through its packaged backend resource
- **AND** no runtime GLSL-only dependency is required

### Requirement: Cooked textures SHALL expose streamable mip metadata

Cook SHALL preserve an explicit KTX2 level index containing byte offset, byte size, dimensions, and format for every mip level. The cook manifest SHALL record the texture's streaming eligibility, full mip count, resident-byte cost per mip prefix, and base mip-tail boundary. The base tail SHALL be the smallest complete set of coarse mips whose largest level does not exceed the configured base dimension, defaulting to 64 pixels, and SHALL include every coarser level through 1x1. Streamable cooked textures SHALL use no whole-file supercompression that prevents independent level reads.

#### Scenario: Manifest describes mip-prefix costs

- **WHEN** a 1024x1024 BC7 texture is cooked for streaming
- **THEN** its manifest entry records each mip-prefix byte cost and a base tail no larger than 64x64
- **AND** the KTX2 level index can resolve each level's file range without scanning payload bytes

#### Scenario: Small texture is entirely base resident

- **WHEN** a source texture is no larger than the configured base dimension
- **THEN** all its mip levels are classified as base data
- **AND** runtime streaming does not issue avoidable high-detail reads for it

### Requirement: Import and native mesh save SHALL produce independently readable LOD payloads

When a mesh with a whole-mesh LOD chain is imported or saved with streaming enabled, the asset pipeline SHALL write a versioned binary streaming payload containing one independently readable chunk per LOD. Its descriptor SHALL contain the content key, schema version, per-LOD byte offset, compressed and uncompressed sizes, vertex/index layout, bounds, submesh ranges, and resident-byte cost. Geometry chunks SHALL be self-contained plain data and SHALL NOT require scene, material, RHI, or `EntityManager` access to decode. The mesh's serialized metadata SHALL reference the payload by content key while retaining existing LOD thresholds, flags, and material assignments.

Streaming payload cache entries SHALL use an `MSTR_` namespace and a key covering full source geometry, LOD thresholds, vertex layout, and payload schema version. Existing non-streamable and single-LOD meshes SHALL remain valid without a streaming payload.

#### Scenario: LOD chunks are independently addressable

- **WHEN** a mesh with three LODs is saved as streamable
- **THEN** its descriptor contains three non-overlapping LOD chunk ranges and their resident-byte costs
- **AND** reading one LOD chunk does not require reading or decoding another LOD

#### Scenario: Geometry edit invalidates the payload

- **WHEN** positions, indices, submesh ranges, or vertex layout change before the next save
- **THEN** the `MSTR_` cache key changes
- **AND** the old payload cannot be associated with the edited mesh by content key

#### Scenario: Single-LOD mesh needs no sidecar

- **WHEN** an ordinary mesh has no additional LOD meshes
- **THEN** native save leaves its streaming descriptor empty
- **AND** the runtime treats LOD 0 as its non-evictable base

### Requirement: Cook and package SHALL persist mesh streaming payloads as first-class artifacts

The cook manifest SHALL add a `stream_meshes` section mapping each mesh streaming content key to its validated payload and schema metadata. Package SHALL include those payloads in the pak, and runtime SHALL resolve them through `AssetBackend` by the descriptor content key. Cook SHALL report a descriptor whose referenced payload is missing, stale, or invalid; it SHALL NOT silently mark that descriptor as streamable. Meshes without streaming descriptors SHALL continue through the existing passthrough and non-evictable runtime path.

#### Scenario: Packaged streamable mesh loads without source assets

- **WHEN** a pak containing a scene and its `stream_meshes` payload is run with the source model and DDC unavailable
- **THEN** the base LOD and subsequent requested LODs load from the pak by content key
- **AND** the existing LOD thresholds and material mapping remain unchanged

#### Scenario: Invalid required stream payload is visible

- **WHEN** a mesh descriptor names a missing or corrupt streaming payload selected for cooking
- **THEN** cook reports the content key and validation failure
- **AND** the invalid payload is not emitted as a valid `stream_meshes` artifact

### Requirement: Cook and package SHALL include probe-volume assets and sampling shaders

Scene asset discovery SHALL enumerate every valid canonical probe-asset reference as a versioned binary passthrough asset. Cook SHALL validate its header and payload, record content hash and schema/baker versions, and include every probe sampling shader and define permutation in backend discovery and DDC keys. Probe assets SHALL NOT be generated during cook or package. Missing, corrupt, or unsupported assets SHALL fail loudly; stale-but-valid assets SHALL be reported explicitly.

#### Scenario: Packaged Sponza scene loads its probes

- **WHEN** the Sponza probe scene is cooked, packaged, and booted without loose assets or a host DDC
- **THEN** the pak contains the probe asset at its canonical scene-relative path and all active backend sampling shader variants
- **AND** pak loading performs the same validation as loose-file loading
- **AND** runtime statistics confirm that the packaged probe generation loaded and rendered without fallback

#### Scenario: Missing probe payload fails package preparation

- **WHEN** a scene references a probe asset that is absent or fails validation
- **THEN** cook or package exits nonzero naming the component and canonical asset path
- **AND** no self-contained success is reported and no partial pak is left behind

#### Scenario: Probe changes invalidate the manifest content

- **WHEN** a probe asset is rebaked with different lighting content while its canonical path remains unchanged
- **THEN** the next cook records the new content hash and packages the new bytes
- **AND** unchanged unrelated cooked assets retain their cache hits

### Requirement: WebGPU packages SHALL contain a complete basic-renderer artifact set

The cook manifest and pak SHALL include every WGSL stage and target-specific reflection sidecar required for the selected scene's basic deferred HDR-off/on operation, including runtime-created sky/terrain/particle/postprocess/RmlUi shaders used by that scene. They SHALL NOT require host DDC, source GLSL, or compiler libraries at runtime.

#### Scenario: Isolated WebGPU pak is complete

- **WHEN** a WebGPU package is booted without source assets or host DDC
- **THEN** every basic-renderer shader resolves from the pak and the manifest contains no unresolved required artifact

### Requirement: D3D12 packages SHALL contain the complete enabled native artifact set
D3D12 manifests and paks SHALL include every DXIL/reflection artifact required by enabled basic, compute, cluster, and indirect paths, including orientation variants and backend-owned conversion kernels. Runtime SHALL NOT require source GLSL, host DDC, or compiler libraries. D3D12 visibility artifacts SHALL NOT be included.

#### Scenario: Isolated D3D12 pak is complete

- **WHEN** a D3D12 package boots without source assets, host DDC, Slang, SPIRV-Cross, or DXC
- **THEN** every enabled native shader resolves from the pak and the manifest contains no unresolved required artifact

#### Scenario: Runtime capability fallbacks retain cooked artifacts

- **WHEN** a cooked scene can select indirect and whole-mesh paths on different devices
- **THEN** the pak contains every selectable cooked variant and packaged activation matches unpackaged behavior without ad-hoc compilation
