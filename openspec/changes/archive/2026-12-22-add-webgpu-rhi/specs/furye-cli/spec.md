# furye-cli delta

## MODIFIED Requirements

### Requirement: `furye-cli` SHALL provide `cook` and `package` subcommands

`furye-cli` SHALL add:

- `cook <scene> [--texture-target <target>] [--rhi <list>] [--ddc <path>]` - runs the cook step per the `asset-cooking` spec and writes the cook manifest. Texture-target values are defined by that spec; the RHI list accepts `opengl,vulkan,metal,webgpu` subject to host/target support.
- `package <scene> [--compression none|lz4] [--rhi <list>] [--output <path>]` - runs cook if no fresh manifest exists, then packs per the `pak-packaging` spec.

Each SHALL accept `--help` and print its own usage. Combined, `furye-cli package scene.bin` SHALL leave a deployable `scene.pak` next to the scene. WebGPU reports SHALL distinguish compiled basic-renderer permutations from explicitly unsupported GPU-driven exclusions.

#### Scenario: One-shot package

- **WHEN** a user runs `furye-cli package scene.bin` on a never-cooked scene
- **THEN** cook runs first (writing the manifest), then packaging runs
- **AND** `scene.pak` appears next to the scene file

#### Scenario: Cook-only invocation

- **WHEN** a user runs `furye-cli cook scene.bin --texture-target legacy`
- **THEN** the DDC is populated, the manifest is written, and no `.pak` is produced

#### Scenario: WebGPU-only invocation

- **WHEN** a user runs `furye-cli package scene.bin --rhi webgpu`
- **THEN** only supported WGSL/reflection shader artifacts are packed and the report lists any advanced-path exclusions
