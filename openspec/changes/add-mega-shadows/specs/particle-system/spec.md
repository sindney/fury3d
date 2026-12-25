# particle-system

## MODIFIED Requirements

### Requirement: ParticleSystem SHALL support module-driven authoring

`ParticleSystem` SHALL own a struct-per-module configuration covering the
minimum authoring surface required for fire + smoke:

- `EmissionModule { float rateOverTime; std::vector<Burst> bursts; }`
- `ShapeModule { ShapeType type; Vector3 scale; float radius; float angle; }`
  where `ShapeType ∈ { BOX, SPHERE, CONE }`
- `VelocityModule { Vector3 linear; float speed; bool inheritFromParent; }`
- `ColorOverLifetimeModule { Gradient color; }` (Unity-style gradient: list of
  `(time01, Color)` pairs, linearly interpolated at lookup time)
- `SizeOverLifetimeModule { AnimationCurve size; }` (Unity-style curve: list
  of `(time01, float value)` keys, linearly interpolated at lookup time; the
  value is the multiplier applied to the initial size)
- `RotationOverLifetimeModule { float angularVelocity; }`
- `RendererModule { std::string materialName; BlendMode blendMode;
  bool receiveShadows = true; }` where `BlendMode ∈ { ALPHA, ADDITIVE }`.
  `receiveShadows` dims particles by the dominant shadow-casting light's
  map (point cube / single-map dir / CSM / spot — see `transparent-rendering`
  shadow spec) with an ambient floor. The pipeline picks ONE dominant
  casting light per renderer (by `intensity / distance²` to the emitter's
  world position), so each emitter focuses on its locally dominant
  shadow source. Only lights that hold a shadow map or atlas tile this frame
  (see `mega-shadow-atlas`) are eligible; a casting light without one is
  skipped. The flag applies to ALPHA systems only — ADDITIVE systems
  are light-emitting by convention and SHALL never be shadowed.

Each module SHALL have a `Load/Save` pair that round-trips through the scene
serializer so emitters survive save → reload. A default-constructed module
SHALL be safe to use (no null deref on first `Update`).

#### Scenario: Color gradient is sampled by age

- **WHEN** a particle has `age = 0.5` and `lifetime = 1.0` and the
  `ColorOverLifetimeModule.color` is `[(0, white), (1, black)]`
- **THEN** the sampled color is 50% gray

#### Scenario: Size curve multiplier is applied at render

- **WHEN** a particle has initial size `2.0` and the
  `SizeOverLifetimeModule.size` evaluated at `t=0.5` returns `0.3`
- **THEN** the rendered quad is `0.6` units wide
