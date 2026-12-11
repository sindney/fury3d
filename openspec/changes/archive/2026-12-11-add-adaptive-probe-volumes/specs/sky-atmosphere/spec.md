## ADDED Requirements

### Requirement: SkyAtmosphere SHALL export the current ambient sky as RGB L2 spherical harmonics

`SkyAtmosphere` SHALL derive an RGB L2 ambient probe from the sky-view LUT's atmosphere radiance, sun direction, and viewer height, excluding discs and clouds. It SHALL expose an immutable GPU coefficient texture to probe rendering with the shared SH basis and no per-frame CPU readback. Coefficients SHALL update on relevant input changes and be reused in steady state. Visible sky, sun light, and ambient probe SHALL use consistent directions and color spaces.

#### Scenario: Time of day updates ambient coefficients

- **WHEN** time of day changes from noon to sunset with probe sky occlusion enabled
- **THEN** the exported ambient SH coefficients change to the sunset sky response before the next affected frame
- **AND** baked sky visibility is reused without a bake or layout change

#### Scenario: Static sky does not regenerate data

- **WHEN** atmosphere parameters and time remain unchanged across consecutive frames
- **THEN** the ambient SH generation and coefficient values remain stable
- **AND** scenes without probe sky occlusion retain their previous sky-rendering cost and output
