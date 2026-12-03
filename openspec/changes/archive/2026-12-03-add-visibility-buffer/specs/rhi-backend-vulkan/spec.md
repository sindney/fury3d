## ADDED Requirements

### Requirement: Vulkan SHALL query and enable visibility atomic features without affecting legacy device support

The Vulkan backend SHALL query 64-bit integer shader support, storage-buffer 64-bit atomics, fragment stores and atomics, indirect count, required limits, and shader translation support for the packed hybrid path. It SHALL enable validated features when available and expose each visibility mode through RHI capabilities. It SHALL also validate the 32-bit two-pass software-only path. Device creation for legacy rendering SHALL NOT require these optional features. Missing 64-bit or indirect-count support SHALL select the validated compatibility path rather than disabling visibility; devices lacking all required visibility modes SHALL retain an existing valid path.

#### Scenario: MoltenVK runs the compatibility visibility path

- **WHEN** Vulkan initializes through MoltenVK on macOS without 64-bit buffer atomics or indirect count
- **THEN** the log reports the queried capabilities and actual probe results
- **AND** visibility activates the software-only two-pass path when its 32-bit operations validate
- **AND** no 64-bit atomic or indirect draw command is submitted
- **AND** unsupported visibility requests retain indirect cluster or legacy rendering where the compatibility path also fails

### Requirement: Vulkan SHALL implement synchronized visibility storage in compute and fragment shaders

The Vulkan backend SHALL compile and bind SPIR-V for packed 64-bit software and hardware-visibility rasterization where supported and for the common 32-bit two-pass software path. It SHALL allocate compatible buffer usage and record clear-to-write, compute-to-compute, compute-write, fragment-write, resolve-read, and readback dependencies required by the active mode. Descriptor and reflection handling SHALL preserve packed raster types, 32-bit-pair resolve reads, and correct buffer bindings. Resources SHALL remain valid through submitted GPU work.

#### Scenario: Vulkan visibility producers complete before resolve

- **WHEN** Vulkan software and hardware raster routes write packed visibility words and material resolve reads them
- **THEN** recorded barriers make every producer write visible to the resolve fragment stage
- **AND** validation reports no synchronization, descriptor, or integer-atomic errors
- **AND** resolved output contains no stale or partially updated words

#### Scenario: Vulkan compatibility depth pass completes before identity pass

- **WHEN** the 32-bit compatibility path executes two software raster dispatches before resolve
- **THEN** a barrier completes every depth write before the identity dispatch
- **AND** a second barrier completes identity writes before resolve
- **AND** readback matches the packed-path nearest-depth and tie-break results

### Requirement: Vulkan visibility acceptance SHALL distinguish compatibility-layer and native-host results

Available Vulkan-on-macOS semantic, compatibility, fallback, and packaged tests SHALL run during the change, including the full two-pass visibility path. Final acceptance on native Windows Vulkan SHALL execute the packed 64-bit and compatibility probes, validate the active path with validation layers, inspect a capture of the active visibility work and any indirect material fallback, verify exact atomic results for the active encoding and mixed-path output, and measure performance on the native driver. When dynamic packed execution fails, the validated 32-bit two-pass path SHALL be accepted as the native rendering and capture lane without requiring another device. A MoltenVK limitation SHALL NOT be represented as a native Vulkan failure, and a compatibility-layer pass SHALL NOT substitute for native performance evidence.

#### Scenario: Native Windows Vulkan visibility capture

- **WHEN** a native Windows Vulkan device captures a visibility tank frame
- **THEN** the capture contains the active software-raster dispatches, supported hardware-visibility or documented indirect material-fallback draws, all required barriers, and material resolve
- **AND** replay and readback confirm packed or 32-bit depth/identity winners for the active encoding and per-route counts
- **AND** final GBuffer and images agree with the indirect cluster reference within tolerance
- **AND** a failed dynamic packed probe selects the validated 32-bit two-pass lane rather than requiring a different device

#### Scenario: MoltenVK compatibility path cannot execute correctly

- **WHEN** the macOS compatibility layer also fails a required 32-bit visibility operation
- **THEN** automated tests record the explicit fallback and the native Windows task remains required
- **AND** the shared Vulkan implementation and shaders are still buildable and testable where supported
