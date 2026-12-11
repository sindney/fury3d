## ADDED Requirements

### Requirement: A maintained Sponza sample SHALL demonstrate adaptive diffuse GI and sky occlusion

The examples SHALL contain a reproducible Sponza probe project that references the canonical source without a duplicate model. Its saved scene SHALL include static architecture, direct lighting, HDR PBR settings, an enabled fitted `AdaptiveProbeVolume`, a checked-in bake configuration, and stable open, covered, level-transition, and thin-wall cameras. Documentation SHALL provide headless bake, render, and capture commands and identify the probe asset as rebuildable content.

#### Scenario: Sponza bake and inspection are reproducible

- **WHEN** a developer follows the documented headless bake and capture commands
- **THEN** the same canonical Sponza source and saved settings produce the expected placement statistics and stable inspection views
- **AND** the captures show diffuse indirect and spatial sky occlusion that disappear in the probe-off reference

#### Scenario: Showcase comparisons remain available

- **WHEN** the Sponza validation entry points are run
- **THEN** fixed-seed bake verification and probe-on/off comparison are available
- **AND** indirect-GBuffer/visibility comparison runs where the content is eligible
- **AND** island and tank showcases remain reachable and distinct from Sponza

#### Scenario: Sky comparison reuses one bake

- **WHEN** the Sponza noon and sunset captures are generated
- **THEN** both use identical geometry, cameras, brick layout, and probe-asset content hash
- **AND** only declared sky/time-of-day state and resulting lighting differ

#### Scenario: Existing showcases remain available

- **WHEN** the maintained example entry points are inspected after adding Sponza
- **THEN** island, tank/feature-showcase, and Sponza each retain a documented launch path and distinct purpose
