# showcase-scenes Specification

## Purpose
TBD - created by archiving change refactor-automation-and-sample-scenes. Update Purpose after archive.
## Requirements
### Requirement: Importable source assets SHALL have one canonical sample location

Importable FBX, glTF, and related source models grouped under `examples/Projects/samples` SHALL remain the canonical source assets for the showcase scenes. Showcase projects SHALL reference or reproducibly import these assets without maintaining duplicate source copies. Generated engine scenes, imported textures, and project-specific settings SHALL live with the consuming project rather than being mixed into the source-asset directory.

#### Scenario: Locate a showcase model source

- **WHEN** a developer inspects a tank reference or a city kit or character part reference
- **THEN** the tank source is found under `examples/Projects/samples` and the city part source is found under `examples/Projects/city/Parts/`
- **AND** no second maintained source copy of a `samples` model exists in another example project

### Requirement: The feature showcase SHALL contain the requested rendering and animation features

A maintained feature-showcase scene SHALL live at `examples/Projects/city/city.bin` and combine the merged city statics, island terrain and infinite ocean, static 08:00 sky with clouds, shadowed directional sun with CSM and point street lights, factory smoke particles, instanced grass and palms, and animated human and pet characters. It SHALL provide a `MainCamera` inspection camera, saved render settings, and `FeatureGame.lua` entry point with HDR-off/HDR-on runs and an RmlUi overlay.

#### Scenario: Headless feature inventory passes

- **WHEN** the city feature showcase is inspected through the headless CLI
- **THEN** the five merged groups (`Roads`, `Pavement`, `BuildingsCommercial`, `BuildingsIndustrial`, `StreetProps`), terrain/ocean/sky, lights, the `SmokePlume` particle system with lifetime alpha fade (and no campfire emitter nodes), `GrassField`/`PalmTreeGrove` instances, and `MiniMaleA`, `MiniFemaleB`, `CubeHuman`, `CubeDog`, `CubeCat` with playing idle clips (plus `CubeHuman` `walk`/`run` clips) are present and survive a save/load round trip
- **AND** the scene loads without a graphics context

#### Scenario: HDR variants render the same fixture

- **WHEN** the sample runs with HDR disabled and enabled
- **THEN** both runs use the same scene content and camera
- **AND** only the declared rendering configuration and associated output metadata differ

#### Scenario: Game UI overlays the rendered scene

- **WHEN** the feature-showcase capture is taken
- **THEN** the `ui/feature_overlay.rml` document is visible above the 3D scene
- **AND** its layout, text, and controls render without corrupting the underlying scene

### Requirement: The canonical island SHALL combine terrain, kraut vegetation, and infinite ocean

A maintained island scene SHALL contain terrain representing an island, kraut tree vegetation placed on that terrain, and the engine's infinite-ocean rendering around it. The terrain SHALL provide the collision and walkable beach spawn required by IslandGame. Vegetation, terrain, ocean, lighting, atmosphere, and render settings SHALL be saved as project content or reproducible project setup rather than transient editor-only state.

#### Scenario: Island content survives round trip

- **WHEN** the island scene is saved and loaded into a fresh scene
- **THEN** terrain, kraut vegetation, ocean configuration, and render settings retain their semantic values
- **AND** no editor-only helper is introduced into the saved hierarchy

#### Scenario: Island renders water to the horizon

- **WHEN** the island sample is captured from its inspection camera
- **THEN** the island terrain and kraut trees are visible
- **AND** ocean rendering surrounds the land without exposing a finite water-plane edge

### Requirement: IslandGame SHALL use the canonical island project

`examples/IslandGame.lua` SHALL boot the canonical island scene and retain the existing main menu, options, pause, HUD, and FPS-player flow. Its RmlUi documents and styles SHALL be organized as reusable project assets so the feature-showcase overlay can share appropriate resources without duplicating them.

#### Scenario: Launch IslandGame

- **WHEN** `examples/IslandGame.lua` starts
- **THEN** it loads the canonical island project and displays the main menu over the live scene
- **AND** Start still enters a walkable FPS-player state

### Requirement: Example cleanup SHALL preserve reachable entry points and unique demonstrations

Example scenes and scripts SHALL be reorganized around the canonical showcases and retained feature-specific samples. Before an existing scene or script is removed, its references and unique demonstration or test coverage SHALL be inventoried and migrated. The user's grouped source assets SHALL NOT be deleted as part of duplicate-scene cleanup, and generated build outputs SHALL NOT be treated as maintained sample content.

#### Scenario: Remove a redundant sample

- **WHEN** a redundant sample is deleted or replaced by a canonical showcase
- **THEN** every repository reference is updated or removed
- **AND** its unique feature coverage is present in a retained sample or automated scenario

#### Scenario: Discover the maintained examples

- **WHEN** a developer reads the examples documentation
- **THEN** the two canonical showcases, their entry points, required assets, and retained feature-specific samples are listed with current paths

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
- **AND** island and city feature showcases remain reachable and distinct from Sponza

#### Scenario: Sky comparison reuses one bake

- **WHEN** the Sponza noon and sunset captures are generated
- **THEN** both use identical geometry, cameras, brick layout, and probe-asset content hash
- **AND** only declared sky/time-of-day state and resulting lighting differ

#### Scenario: Existing showcases remain available

- **WHEN** the maintained example entry points are inspected after adding Sponza
- **THEN** island, city feature-showcase, and Sponza each retain a documented launch path and distinct purpose

