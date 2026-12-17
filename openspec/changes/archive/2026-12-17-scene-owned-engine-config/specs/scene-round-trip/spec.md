## MODIFIED Requirements

### Requirement: Scenes SHALL round-trip the render settings block

A `Scene` saved by the engine SHALL round-trip the `renderSettings` block (referenced pipeline path, wind parameters, and the ordered postprocess chain) and its sibling config file (console variable values), with stable values in addition to the structural and semantic invariants. A scene without a config SHALL load with every variable at its default-layer value. Camera component serialization remains covered by the canonical document comparison.

#### Scenario: Round-trip preserves the postprocess chain

- **WHEN** a `Scene` with a postprocess chain in `renderSettings` is saved and reloaded
- **THEN** the reloaded scene has the same effects in the same order with the same enabled flags and persistent parameters

#### Scenario: Round-trip preserves engine-wide settings

- **WHEN** a `Scene` whose config sets `r.hdr` = `"1"` and `r.csm` = `"1"` is saved and reloaded
- **THEN** the reloaded scene reports the same config names and values, and HDR and CSM enabled
- **AND** the saved scene document contains no console variable values

#### Scenario: Scene without a config still loads

- **WHEN** a scene saved without a config is loaded
- **THEN** loading returns true
- **AND** every console variable holds its default-layer value
