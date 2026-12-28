# Spec Delta

## MODIFIED Requirements

### Requirement: `furye-cli` SHALL provide `cook` and `package` subcommands

`furye-cli` SHALL add:

- `cook <scene> [--texture-target <target>] [--rhi <list>] [--ddc <path>]` - runs the cook step per the `asset-cooking` spec and writes the cook manifest. Texture-target values are defined by that spec; the RHI list accepts `opengl,vulkan,metal,webgpu,d3d12` subject to host/target support.
- `package <scene> [--compression none|lz4] [--rhi <list>] [--output <path>]` - runs cook if no fresh manifest exists, then packs per the `pak-packaging` spec.

Each SHALL accept `--help` and print its own usage. Combined, `furye-cli package scene.bin` SHALL leave a deployable `scene.pak` next to the scene. WebGPU reports SHALL distinguish compiled basic-renderer permutations from explicitly unsupported GPU-driven exclusions. D3D12 reports SHALL distinguish core, orientation, and native-conversion artifacts without claiming visibility variants compiled.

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

#### Scenario: D3D12-only invocation

- **WHEN** a user runs `furye-cli package scene.bin --rhi d3d12`
- **THEN** only required DXIL/reflection and native D3D12 backend artifacts are packed and the report identifies their orientation/profile/fallback roles

## ADDED Requirements

### Requirement: furye-cli SHALL validate D3D12 shader permutations headlessly
`furye-cli shaderc --all --rhi=d3d12` SHALL validate signed DXIL and reflection for every supported native permutation without creating a GPU device. Failures SHALL return nonzero with shader, stage, permutation, and profile context.

#### Scenario: D3D12 shaderc needs no display or GPU
- **WHEN** D3D12 shaderc runs on a Windows build host without a display or usable D3D12 device
- **THEN** host compilation and DXIL validation still run and no window or graphics device is created

#### Scenario: D3D12 shader failure is actionable
- **WHEN** HLSL lowering, DXIL validation, or D3D12 reflection rejects a permutation
- **THEN** the command exits nonzero and names the shader, stage, permutation, profile, and failing operation
