## ADDED Requirements

### Requirement: The HDR PBR pipeline SHALL add probe-volume diffuse indirect lighting exactly once

When at least one valid enabled `AdaptiveProbeVolume` covers an opaque deferred pixel, the HDR PBR lighting stage SHALL evaluate and add its diffuse indirect irradiance, including the separately controlled sky-occlusion term. The probe result SHALL be multiplied by the receiver's diffuse albedo through the same energy-conserving diffuse path as other irradiance and SHALL NOT modify metallic specular, direct-light, emissive, sky-background, transparent, or postprocess terms. Visibility-resolved, indirect-cluster, and ordinary deferred GBuffer pixels SHALL consume the same probe lighting implementation. `DeferredLightingLambert.json` and the LDR Lambert shaders SHALL remain unchanged.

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
