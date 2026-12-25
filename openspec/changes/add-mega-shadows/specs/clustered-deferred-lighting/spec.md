# clustered-deferred-lighting

## MODIFIED Requirements

### Requirement: Clustered lighting SHALL be optional and capability-gated

The deferred renderer SHALL retain the existing per-light accumulation path and SHALL use clustered local-light shading only when the user enables it and the active backend reports all required compute, storage-buffer, barrier, and shader-compilation capabilities. The setting SHALL default to disabled. An unsupported request SHALL render through the fallback without failing scene load or leaving stale cluster resources active, and SHALL report the unavailable state through the editor and logs. Shadow storage SHALL follow the active shadow mode (see `mega-shadow-atlas`): in atlas mode the number of shadow-casting local lights SHALL be limited only by the shadow budget, and in per-light mode more than 6 shadow-casting point lights or more than 6 shadow-casting spot lights SHALL fall back to the per-light path.

#### Scenario: Supported backend enables clustering

- **WHEN** clustered lighting is enabled on a backend with all required capabilities
- **THEN** visible point and spot lights are evaluated through the clustered lighting path

#### Scenario: Unsupported backend falls back

- **WHEN** clustered lighting is requested on a backend lacking a required capability
- **THEN** the frame uses the existing per-light deferred path and the editor reports that clustering is unavailable

#### Scenario: Legacy scene defaults to fallback

- **WHEN** a scene without a clustered-lighting setting is loaded
- **THEN** clustered lighting is disabled and rendering uses the existing deferred path

#### Scenario: Atlas mode lifts the shadow-count limit

- **WHEN** clustered lighting is enabled in atlas mode in a scene with 9 shadow-casting point lights and a point budget of at least 9
- **THEN** the frame uses the clustered lighting path
- **AND** all 9 point lights are shadowed from the atlas

#### Scenario: Per-light mode keeps the six-slot limit

- **WHEN** clustered lighting is requested in per-light mode in a scene with 7 shadow-casting point lights
- **THEN** the frame uses the per-light deferred path and the editor reports that clustering is unavailable

## ADDED Requirements

### Requirement: Clustered shadow sampling SHALL read the shadow atlas

In atlas mode the clustered lighting shader SHALL sample all local-light shadows from the single atlas texture, using each light's tile rect carried in the cluster light record and the spot shadow matrices indexed by slot. It SHALL NOT declare per-light cube or 2D shadow sampler arrays. A cluster light without a tile SHALL be evaluated unshadowed.

#### Scenario: One shadow sampler

- **WHEN** the clustered lighting shader is compiled in atlas mode
- **THEN** it declares exactly one shadow sampler
- **AND** every declared sampler is bound on every draw

#### Scenario: Unbudgeted light in a cluster

- **WHEN** a cluster contains a shadow-casting light that has no tile this frame
- **THEN** the light's contribution is evaluated without a shadow term

#### Scenario: Atlas and per-light paths agree

- **WHEN** the same scene renders through the clustered path in atlas mode and through the per-light path with budgets large enough to cover every light
- **THEN** the two images agree within the established rendering comparison tolerance
