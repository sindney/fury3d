## MODIFIED Requirements

### Requirement: Cluster draws SHALL integrate with the existing deferred GBuffer without duplication

When the indirect cluster path is active, cluster draws SHALL write the same GBuffer attachments, material decoding, and linear view-depth semantics as legacy opaque static draws. When visibility rendering is active, selected eligible clusters SHALL instead write compact visibility records and a subsequent material resolve SHALL reconstruct those same GBuffer and depth semantics. Eligible cluster units SHALL be excluded from every other direct opaque, initial PreZ, and indirect GBuffer loop so they are not drawn or resolved twice. Deferred local-light assignment, lighting, sky, and postprocessing SHALL remain unchanged. Initial shadow and secondary-view passes MAY retain their existing whole-mesh geometry path, and the renderer SHALL NOT claim camera cluster selection accelerates them.

#### Scenario: Clustered tank matches LOD-zero GBuffer

- **WHEN** the tank renders at a threshold selecting only LOD-zero clusters and the legacy path renders the same source geometry
- **THEN** their GBuffer and final images agree within the established backend comparison tolerance
- **AND** no unit appears in both legacy and indirect opaque draws

#### Scenario: Visibility tank matches indirect cluster GBuffer

- **WHEN** the same selected tank cut renders through visibility mode and indirect cluster GBuffer mode
- **THEN** their GBuffer, resolved depth, and final images agree within the established backend comparison tolerance
- **AND** no eligible unit appears in legacy opaque, initial PreZ, or indirect cluster GBuffer submission

#### Scenario: Clustered lighting remains downstream

- **WHEN** clustered local lighting is enabled with either cluster geometry rendering mode
- **THEN** geometry clusters feed the existing GBuffer directly or through visibility resolve
- **AND** light-cluster assignment and deferred shading use their existing inputs without a second lighting model
