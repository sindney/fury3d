## ADDED Requirements

### Requirement: SkyAtmosphere SHALL export the current ambient sky as RGB L2 spherical harmonics

`SkyAtmosphere` SHALL derive an RGB second-order spherical-harmonic ambient probe from the same atmosphere radiance, sun direction, and viewer-height inputs used by the sky-view LUT, excluding sun/moon discs and cloud composition so direct and specialized cloud lighting are not duplicated. It SHALL expose an immutable GPU coefficient-texture snapshot to probe-volume rendering using the shared engine SH basis and direction conventions, without a per-frame CPU readback. The coefficients SHALL update when time of day or relevant atmosphere parameters change, while unchanged steady-state frames SHALL reuse the current snapshot. The visible sky, sun light, and ambient probe SHALL NOT use conflicting sun directions or color spaces.

#### Scenario: Time of day updates ambient coefficients

- **WHEN** time of day changes from noon to sunset with probe sky occlusion enabled
- **THEN** the exported ambient SH coefficients change to the sunset sky response before the next affected frame
- **AND** baked sky visibility is reused without a bake or layout change

#### Scenario: Static sky does not regenerate data

- **WHEN** atmosphere parameters and time remain unchanged across consecutive frames
- **THEN** the ambient SH generation and coefficient values remain stable
- **AND** scenes without probe sky occlusion retain their previous sky-rendering cost and output
