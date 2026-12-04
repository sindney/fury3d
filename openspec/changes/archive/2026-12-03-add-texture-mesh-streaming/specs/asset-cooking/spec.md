# asset-cooking

## ADDED Requirements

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
