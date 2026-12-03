## ADDED Requirements

### Requirement: Metal SHALL validate native 64-bit visibility atomics before renderer integration

The Metal backend SHALL probe deployment-target and device support for native-MSL 64-bit storage-buffer atomic minimum or maximum in both compute and fragment shaders. The probe SHALL execute known concurrent depth and identity updates, validate fragment primitive IDs for indexed indirect triangle identity, and read back the resulting words. Metal raster writers SHALL use native MSL because the pinned SPIRV-Cross does not emit 64-bit MSL atomics. Cross-compiled material resolve SHALL read packed storage as 32-bit word pairs without requiring 64-bit MSL atomics. Visibility activation SHALL depend on validated execution rather than on a device-name assumption.

#### Scenario: Native Metal atomic probe

- **WHEN** the focused Metal probe issues overlapping packed visibility updates from compute and fragment shaders
- **THEN** readback matches the selected nearest-depth records for both stages
- **AND** the generated MSL uses native 64-bit buffer atomics without a split-word emulation

#### Scenario: Metal lacks a required atomic stage

- **WHEN** either compute or fragment visibility atomics cannot compile or execute correctly
- **THEN** the backend reports visibility rendering unavailable with the failed stage
- **AND** existing indirect cluster and legacy rendering remain operational

### Requirement: Metal SHALL synchronize and retain visibility resources across encoder boundaries

The Metal backend SHALL bind atomic visibility buffers through per-stage reflected argument indices, declare all resources read or written by indirect hardware-visibility commands, and make compute and fragment atomic writes visible to material resolve. Encoder transitions, indirect command execution, readback, and in-flight retirement SHALL preserve existing Metal render-target orientation and depth conventions. Shared renderer code SHALL remain free of Metal API calls and MSL-specific resource types.

#### Scenario: Compute and graphics visibility writes resolve in one frame

- **WHEN** software rasterization and an indirect hardware-visibility pass write the same Metal visibility buffer before resolve
- **THEN** Metal orders both producers before the resolve encoder
- **AND** every atomic buffer and visible-record resource remains alive until GPU completion
- **AND** resolved orientation and depth match the indirect GBuffer reference

### Requirement: Metal visibility validation SHALL include semantic and native execution evidence

Metal validation SHALL run focused atomic, raster-fixture, tank GBuffer, mixed-path, overflow, cook/pak, render-thread, and AddressSanitizer checks. Tests SHALL confirm actual compute and fragment atomic execution, software and hardware route counts, and resolve output rather than inferring activation from a final image alone. Native Metal performance SHALL be measured separately from Vulkan-on-macOS results.

#### Scenario: Native Metal tank visibility parity

- **WHEN** the tank renders through native Metal visibility and indirect cluster modes at matching cameras and thresholds
- **THEN** selected cluster sets match and GBuffer, depth, and final images agree within tolerance
- **AND** statistics and readback prove both intended raster routes and the expected material resolve batches executed
- **AND** packaged output retains the same behavior without source shaders or host DDC
