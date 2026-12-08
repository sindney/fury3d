## ADDED Requirements

### Requirement: Cook and package SHALL include probe-volume assets and sampling shaders

Scene asset discovery SHALL enumerate every valid canonical probe-asset reference from `AdaptiveProbeVolume` components as a versioned binary passthrough asset. Cook SHALL validate the asset header and payload integrity, record its content hash and schema/baker versions in the manifest, and include every probe sampling shader and define permutation in backend shader discovery and DDC keys. Probe assets SHALL NOT be generated during ordinary cook or package operations. Missing, corrupt, or unsupported referenced assets SHALL fail loudly; stale-but-valid assets SHALL be reported explicitly as stale in the cook report.

Package SHALL store the validated binary payload under the same canonical path the scene references so an isolated pak boot needs no loose probe file. Runtime loading from a pak SHALL perform the same validation as loose-file loading.

#### Scenario: Packaged Sponza scene loads its probes

- **WHEN** the Sponza probe scene is cooked, packaged, and booted without loose assets or a host DDC
- **THEN** the pak contains the probe asset and all active backend sampling shader variants
- **AND** runtime statistics confirm that the packaged probe generation loaded and rendered without fallback

#### Scenario: Missing probe payload fails package preparation

- **WHEN** a scene references a probe asset that is absent or fails validation
- **THEN** cook or package exits nonzero naming the component and canonical asset path
- **AND** no self-contained success is reported and no partial pak is left behind

#### Scenario: Probe changes invalidate the manifest content

- **WHEN** a probe asset is rebaked with different lighting content while its canonical path remains unchanged
- **THEN** the next cook records the new content hash and packages the new bytes
- **AND** unchanged unrelated cooked assets retain their cache hits
