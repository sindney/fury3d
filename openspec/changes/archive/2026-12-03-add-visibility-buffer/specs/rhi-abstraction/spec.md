## ADDED Requirements

### Requirement: The RHI SHALL expose atomic visibility-buffer capabilities

The RHI SHALL separately report compute and fragment storage-buffer 64-bit atomic minimum/maximum support, 32-bit two-pass compatibility support, fragment primitive identifiers, indirect-count support for hybrid routing, and buffer-range limits. A capability SHALL be exposed only after the corresponding native feature and shader path have been validated. Software-only visibility SHALL NOT require indirect count. A backend lacking the 64-bit fragment operation SHALL be limited to the software-only compatibility mode when that mode is validated and SHALL NOT advertise the packed hybrid path. Unsynchronized independent 32-bit depth and identity updates SHALL NOT be treated as an equivalent atomic visibility record.

#### Scenario: Capability report controls visibility activation

- **WHEN** a backend supports 32-bit compute atomics but cannot perform 64-bit fragment visibility writes or indexed indirect count
- **THEN** its capability report marks the packed hybrid route unavailable
- **AND** software-only two-pass visibility can activate when its required operations are validated
- **AND** the renderer otherwise selects its documented fallback before recording the visibility pass

#### Scenario: Packed depth and identity update atomically

- **WHEN** two shader invocations target the same packed visibility pixel with different depth and visible-record values
- **THEN** one 64-bit atomic comparison selects the complete winning word
- **AND** resolve never observes depth from one fragment paired with identity from another

### Requirement: The 32-bit compatibility path SHALL freeze depth before selecting identity

The compatibility path SHALL clear separate 32-bit depth and identity buffers, rasterize every candidate with an atomic depth minimum, execute a barrier that completes all depth writes, and rasterize every candidate again while allowing an atomic identity update only when the candidate depth equals the frozen pixel depth. Resolve SHALL read the resulting pair only after the second barrier. Every cluster SHALL use software rasterization in this mode, including clusters that would be hardware-routed by the packed hybrid path.

#### Scenario: Compatibility path matches packed winner

- **WHEN** the same randomized overlapping triangles run through packed 64-bit and two-pass 32-bit modes
- **THEN** both modes select the same nearest depth and deterministic identity tie-break
- **AND** no identity from a non-nearest triangle appears in the final pair

#### Scenario: Compatibility path runs without indirect count

- **WHEN** visibility runs on a device with validated 32-bit compute atomics but no indirect-count feature
- **THEN** all visible clusters are software-rasterized twice and resolved
- **AND** no indirect draw or uninitialized hardware-visibility command is submitted

### Requirement: The RHI SHALL order visibility writes against all consumers

The command-list API SHALL express storage writes from compute and fragment stages followed by storage reads in material resolve, diagnostics, or subsequent frames. Visibility buffer clear, software rasterization, hardware visibility rasterization, and resolve SHALL have explicit dependencies, and native resource transitions SHALL remain inside the backends. Reusing a visibility allocation in a later frame SHALL NOT overwrite data still read by in-flight work.

#### Scenario: Software raster precedes resolve

- **WHEN** a compute dispatch writes packed visibility words and the full-screen resolve samples them
- **THEN** the RHI records the required compute-write to fragment-read barrier
- **AND** resolve observes the completed nearest-depth values rather than partial dispatch output

#### Scenario: Hardware fragment atomics precede resolve

- **WHEN** a graphics pass writes visibility through fragment atomics before material resolve
- **THEN** the backend makes those fragment writes visible to the resolve stage
- **AND** no native API-specific barrier appears in shared renderer code

### Requirement: Visibility atomic storage SHALL support bounded clearing and diagnostic readback

Visibility storage SHALL use storage-capable RHI buffers with explicit byte size, alignment, and frame lifetime, and SHALL be reset through a non-reallocating GPU operation. Existing buffer readback SHALL return complete packed words or compatibility depth/identity pairs on demand for validation without becoming part of normal rendering. Buffer creation and binding SHALL validate that the target range covers every pixel in the active visibility target.

#### Scenario: Resize clears the complete visibility target

- **WHEN** the viewport changes to a larger size and a new frame begins
- **THEN** the allocation covers the new pixel count with the required alignment
- **AND** every word is initialized to the defined empty value before rasterization
- **AND** no stale pixel or host-visible buffer reallocation is consumed

### Requirement: Visibility compute and resolve SHALL read existing mesh GPU buffers

The RHI SHALL allow cluster merged-index buffers and source vertex buffers to be bound as read-only storage inputs to compute and fragment shaders while retaining their existing vertex/index usage for hardware draws. Backends SHALL allocate the combined native usage and expose explicit strides and offsets through the existing reflection/binding model; shared visibility code SHALL NOT require duplicate CPU mesh copies or backend-specific buffer accessors.

#### Scenario: One merged index allocation feeds both raster routes

- **WHEN** software rasterization reads cluster indices and an indirect hardware draw later uses the same allocation as an index buffer
- **THEN** both operations use valid native usage and synchronized contents
- **AND** the indices and source vertices are not duplicated or re-uploaded for visibility mode
