## ADDED Requirements

### Requirement: The HDR PBR pipeline SHALL add probe-volume diffuse indirect lighting exactly once

When a valid enabled `AdaptiveProbeVolume` covers an opaque deferred pixel, HDR PBR SHALL add its diffuse indirect irradiance, including sky occlusion. The result SHALL be multiplied by diffuse albedo exactly once and SHALL NOT modify specular, direct-light, emissive, sky, transparent, or postprocess terms. Visibility-resolved, indirect-cluster, and ordinary GBuffer pixels SHALL use the same implementation. LDR Lambert SHALL remain unchanged.

#### Scenario: Probe lighting affects diffuse but not specular

- **WHEN** two HDR PBR captures differ only by enabling a valid probe volume on a receiver with known albedo and specular inputs
- **THEN** the diffuse indirect contribution changes by the evaluated probe amount
- **AND** direct and specular-only reference terms remain unchanged

#### Scenario: Visibility path receives the same probe result

- **WHEN** an eligible cluster receiver is rendered with visibility mode enabled and disabled
- **THEN** both outputs contain the same probe diffuse contribution within image-comparison tolerance
- **AND** no second lighting model is introduced for visibility pixels

#### Scenario: No-volume HDR and LDR compatibility

- **WHEN** a scene has no enabled valid probe volume
- **THEN** HDR output matches the pre-probe pipeline within image-comparison tolerance
- **AND** the LDR Lambert pipeline remains pixel-identical with or without a probe component
