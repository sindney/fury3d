## ADDED Requirements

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
