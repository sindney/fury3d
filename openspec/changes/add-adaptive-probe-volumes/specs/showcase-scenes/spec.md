## ADDED Requirements

### Requirement: A maintained Sponza sample SHALL demonstrate adaptive diffuse GI and sky occlusion

The examples SHALL contain a reproducible Sponza probe-volume project that references the canonical Sponza source asset without maintaining a duplicate source model. Its saved scene SHALL include static architectural geometry, appropriate direct lighting, HDR PBR render settings, an enabled fitted `AdaptiveProbeVolume`, a checked-in reproducible bake configuration, and stable inspection cameras for an open area, a covered/interior area, an adaptive-level transition, and a thin-wall leak check. The project documentation SHALL give the headless bake, render, and capture commands and identify the generated probe asset as rebuildable content.

The sample SHALL support fixed-seed bake verification, probe-on/off image comparison, noon/sunset sky-occlusion comparison with one unchanged asset, and indirect-GBuffer/visibility comparison where the content is eligible. Existing island and tank showcases SHALL remain reachable and SHALL NOT be repurposed as the Sponza fixture.

#### Scenario: Sponza bake and inspection are reproducible

- **WHEN** a developer follows the documented headless bake and capture commands
- **THEN** the same canonical Sponza source and saved settings produce the expected placement statistics and stable inspection views
- **AND** the captures show diffuse indirect and spatial sky occlusion that disappear in the probe-off reference

#### Scenario: Sky comparison reuses one bake

- **WHEN** the Sponza noon and sunset captures are generated
- **THEN** both use identical geometry, cameras, brick layout, and probe-asset content hash
- **AND** only declared sky/time-of-day state and resulting lighting differ

#### Scenario: Existing showcases remain available

- **WHEN** the maintained example entry points are inspected after adding Sponza
- **THEN** island, tank/feature-showcase, and Sponza each retain a documented launch path and distinct purpose
