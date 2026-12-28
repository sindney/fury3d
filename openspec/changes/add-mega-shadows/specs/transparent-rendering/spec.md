# transparent-rendering

## MODIFIED Requirements

### Requirement: The transparent pass SHALL sample shadow maps for every supported light kind

In the per-light additive loop (mesh transparents) and the particle draw block, a light with `cast_shadows` and a cached shadow map SHALL have its direct contribution multiplied by the shadow factor sampled from that map. A shadow-casting light that holds no shadow map or atlas tile this frame (see `mega-shadow-atlas`) SHALL contribute unshadowed. The pipeline supports four shadow kinds (see `u_shadow_type` contract):

- **point** (`u_shadow_type = 1`): in per-light mode, cube radial-distance compare per deferred `PointLight.glsl`; in atlas mode, face selection plus a tile-clamped fetch from the shadow atlas with the light's tile rect.
- **dir single-map** (`u_shadow_type = 2`): `z > 1 lit, else z < tex` per deferred `SunLight.glsl` (bias lives in the caster polygon offset).
- **CSM** (`u_shadow_type = 3`): 2DArray `sampler2DArray shadow_buffer_csm` + 4 cascade matrices + `shadow_far` quarter-far splits; cascade select on LINEAR view depth then `z > 1 lit, else z < tex` per deferred `SunLight.glsl` CSM block.
- **spot** (`u_shadow_type = 4`): in per-light mode, 2D map + spot view→shadow UV matrix; in atlas mode, the same matrix with the shadow atlas and the light's tile rect; cone falloff lives in the per-light additive loop, the shadow sample multiplies the same radiance.

Mesh transparents evaluate each light per-unit in the additive loop. The particle draw block uses ONE shadow input per emitter (`ParticleRenderer`): the single dominant casting light, ranked by `intensity / (distance² + ε)` to the emitter's world position among lights that hold a shadow map or atlas tile this frame; if the dir light scores highest (or no spot/point competes) the dir channel is picked, with CSM when the `CASCADED_SHADOW_MAP` switch is on else single-map. The base ambient/emissive pass (`u_light_type = 0`) SHALL NOT be shadowed. Per-light shadow-map temporaries SHALL be released only at end of Execute (the temporary pool recycles by spec mid-frame, which would let a second same-spec caster's draw overwrite the first light's map before the transparent pass reads it); the shadow atlas is pipeline-owned and is not a temporary.

#### Scenario: Every declared sampler is bound every draw

- **WHEN** any shader declares a sampler (2D, cube, or array)
- **THEN** the draw path SHALL bind a matching-target texture to it even when the feature using it is off (dummies allowed) — core GL rejects `glDrawElements` on sampler/target mismatch, and an unbound sampler defaults to unit 0's texture, which silently kills the whole draw

#### Scenario: Shadowed light contributes nothing past its occluder

- **WHEN** a transparent surface is occluded from a shadow-casting point light but lit by a second non-casting light
- **THEN** the first light's additive contribution is zero in the occluded region and the second light's contribution is unaffected

#### Scenario: CSM receive on smoke with sun + CSM on

- **WHEN** the sun is a casting directional, `CASCADED_SHADOW_MAP` is on, and a smoke emitter is in tree shadow
- **THEN** the shadowed region of the emitter darkens per the cascaded compare (cascade selected on linear view depth) and the un-shadowed region stays bright

#### Scenario: Spot receive through occluders

- **WHEN** a casting spot light is aimed through an occluder at a smoke emitter and a BLEND pane
- **THEN** both surfaces darken in the cone's occlusion and remain lit outside it

#### Scenario: Particle picks dominant emitter-local shadow source

- **WHEN** a `ParticleRenderer` has 2 point + 1 spot + the sun casting, and the renderer is closer to the spot than to either point
- **THEN** the renderer receives shadows from the spot OR the sun (whichever dominates the per-renderer rank) — single shadow source per draw

#### Scenario: Transparent surface receives atlas shadows

- **WHEN** a BLEND pane is occluded from a budgeted point light in atlas mode
- **THEN** its additive contribution from that light is zero in the occluded region and the fetch reads only the light's tile

#### Scenario: Unbudgeted light is unshadowed in the transparent pass

- **WHEN** a shadow-casting point light holds no atlas tile this frame
- **THEN** the transparent pass adds its contribution without a shadow term
