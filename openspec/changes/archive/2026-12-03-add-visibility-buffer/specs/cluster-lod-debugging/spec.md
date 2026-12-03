## ADDED Requirements

### Requirement: Visibility controls SHALL report the resolved rendering mode

The existing cluster render controls SHALL provide persisted, default-off visibility enablement and an environment or automation override. The requested preference SHALL remain separate from the active mode; unsupported visibility requests SHALL report a specific fallback reason without rewriting the saved preference or disabling an otherwise valid indirect cluster path. Mode changes SHALL take effect through immutable frame inputs without mutating in-flight resources.

#### Scenario: Unsupported Metal visibility request

- **WHEN** visibility is requested on a Metal device lacking a required visibility feature
- **THEN** the editor reports the missing feature and the active indirect cluster or legacy mode
- **AND** the scene remains visible and the saved visibility preference remains enabled
- **AND** no partially initialized visibility pass executes

### Requirement: Visibility statistics SHALL distinguish rasterization and resolve work

On-demand editor and automation statistics SHALL report the active geometry and visibility encoding modes, software-rasterized and hardware-rasterized unique triangle counts, raster pass and atomic/coverage counts where available, resolve workload, capacity overflow, and fallback counts in addition to the existing cluster counters. Results SHALL remain frame-associated and SHALL NOT introduce normal-frame readback or drive rasterization decisions.

#### Scenario: Read visibility statistics for a captured frame

- **WHEN** automation requests statistics for a completed visibility frame
- **THEN** the returned software and hardware triangle counts sum to the unique submitted raster triangles independently of compatibility pass count
- **AND** resolve and fallback counters belong to that same frame
- **AND** unrelated normal frames perform no statistics readback
