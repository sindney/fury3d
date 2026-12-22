# shader-cross-compile delta

## MODIFIED Requirements

### Requirement: The engine SHALL vendor Slang and cross-compile the GLSL shader set through a pluggable compiler interface

The repo SHALL vendor the Slang compiler (prebuilt binaries + headers, ktx precedent) and CMake SHALL stage it next to the binaries. All cross-compilation SHALL go through an `IShaderCompiler` interface taking a preprocessed GLSL translation unit plus a define set and emitting, per supported target: SPIR-V (Vulkan), MSL source text (Metal), GLSL source (OpenGL passthrough), WGSL source (WebGPU basic renderer), and reflection metadata. The WGSL path SHALL reuse the validated Slang/SPIR-V front end and use Tint for SPIR-V-to-WGSL lowering rather than depending on direct GLSL-to-WGSL support. The interface SHALL allow a glslang+SPIRV-Cross/Tint implementation as a drop-in contingency without changing callers.

#### Scenario: One source, four targets

- **WHEN** the compiler processes `Lambert/GBuffer.glsl` with the `SKINNED_MESH` define
- **THEN** it emits SPIR-V, MSL, GLSL, WGSL, and target-appropriate reflection metadata for the same permutation

#### Scenario: Reflection metadata covers uniforms and textures

- **WHEN** reflection metadata is emitted for the gbuffer shader
- **THEN** it contains entries for `world_matrix`, `bone_matrices`, and the material texture samplers with their offsets and target-specific bindings

### Requirement: The shader set SHALL be made strict-portable before backend bring-up

The GLSL sources SHALL avoid constructs the compiler rejects while preserving the one-file-all-stages injected-define model, the `#include` preprocessor, JSON-declared permutation defines, and GLSL default-uniform semantics. A `furye-cli shaderc` mode SHALL compile every supported shader entry x define permutation in the engine's pipeline JSONs for all requested targets and report failures by shader, permutation, and target. The WebGPU supported set SHALL cover the basic deferred/HDR acceptance scenarios and explicitly exclude compute, GPU cluster, indirect, and visibility permutations; exclusions SHALL be listed rather than reported as compiled.

#### Scenario: Full supported permutation matrix compiles

- **WHEN** `furye-cli shaderc --all --rhi=webgpu` runs over the basic renderer pipeline JSONs
- **THEN** every in-scope shader entry compiles to validated WGSL, or the command exits non-zero naming each failing (shader, permutation, target)
- **AND** the report separately identifies unsupported GPU-driven exclusions

#### Scenario: Uniform initializer survives cross-compilation

- **WHEN** a GLSL uniform has a scalar, integer, or vector initializer (e.g. `uniform float ambient_factor = 1;`)
- **THEN** the compiler records its bytes in the reflection sidecar and reflection-driven backends seed the CPU constant-buffer shadow with that value before any explicit bind

#### Scenario: Packaged Metal game loads MSL

- **WHEN** a packaged game boots with `--rhi=metal` and no loose DDC or compiler
- **THEN** shader modules and their reflection sidecars load from the pak and rendering completes without invoking Slang

### Requirement: The runtime SHALL load backend-appropriate shader blobs with source fallback for OpenGL

At runtime the active RHI SHALL load its blob format (SPIR-V/MSL/GLSL/WGSL) from the pak or loose files. In editor/development runs on backends that support those runs, a missing blob SHALL be produced on demand through the compiler + DDC. The OpenGL backend SHALL retain the direct GLSL source compile path as the ultimate fallback. Packaged WebGPU SHALL require pre-cooked WGSL and reflection and SHALL NOT load a native compiler into the runtime.

#### Scenario: Packaged Vulkan game loads SPIR-V

- **WHEN** a packaged game boots with `--rhi=vulkan`
- **THEN** shader modules load from SPIR-V blobs in the pak and no GLSL compilation occurs

#### Scenario: Packaged WebGPU game loads WGSL

- **WHEN** a packaged native runtime boots with `--rhi=webgpu` and no loose DDC or compiler
- **THEN** WGSL modules and target-specific reflection load from the pak and rendering completes without invoking Slang or Tint

#### Scenario: Editor shader edit recompiles through DDC

- **WHEN** a shader source file is edited and an editor-supported backend next loads it
- **THEN** the shader is recompiled through the compiler, cached in the DDC, and the new blob is used

## ADDED Requirements

### Requirement: WGSL reflection SHALL describe valid WebGPU resource namespaces

The WebGPU reflection sidecar SHALL carry a schema version and actual `@group`/`@binding` assignments for each stage's uniform buffers, storage buffers, textures, and samplers, including separated texture/sampler bindings and stage visibility. Compilation SHALL reject collisions, out-of-range members, unsupported resource types, and layouts exceeding the guaranteed basic-renderer limits. Existing backend reflection SHALL remain readable under its own schema/version.

#### Scenario: Stage globals cannot collide

- **WHEN** vertex and fragment globals require different buffer layouts
- **THEN** the WGSL pipeline layout assigns valid distinct or compatible entries and runtime name writes reach the correct stage

#### Scenario: Invalid binding layout fails during cook

- **WHEN** a WGSL permutation exceeds the supported bind-group or per-stage resource limits
- **THEN** cook fails with the shader, permutation, and exceeded limit instead of emitting an unusable artifact
