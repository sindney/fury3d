# render-cull-distance

## ADDED Requirements

### Requirement: Light and MeshRender SHALL expose a cull distance

`Light` and `MeshRender` SHALL each expose a `cull_distance` in centimetres, serialized as an optional field, with an inspector row and Lua `GetCullDistance` / `SetCullDistance` bindings. The default SHALL be 0, which means never cull. Negative values SHALL be treated as 0. `InstancedMeshRender` SHALL keep its existing cull distance and its 0 = off meaning.

#### Scenario: Default never culls

- **WHEN** a scene whose lights and mesh renderables have no `cull_distance` field is loaded
- **THEN** every light and mesh renderable has a cull distance of 0 and is never culled by distance

#### Scenario: Round-trip through save and Lua

- **WHEN** a light's cull distance is set to 5000 from Lua, saved, and reloaded
- **THEN** the reloaded light reports 5000

#### Scenario: Negative value

- **WHEN** a cull distance is set to -100
- **THEN** it is treated as 0 and the object is never culled by distance

### Requirement: The camera query SHALL skip mesh renderables beyond their cull distance

A node with a `MeshRender` (static or skinned) SHALL be left out of the camera render query when the distance from the camera to the nearest point of its world AABB exceeds its cull distance. A skipped renderable SHALL NOT be drawn in the opaque, transparent, or forward passes, and SHALL NOT be pickable in the editor.

#### Scenario: Far static mesh is not drawn

- **WHEN** a static mesh with a cull distance of 5000 is 8000 cm from the camera
- **THEN** it is not drawn

#### Scenario: Far skinned mesh is not drawn

- **WHEN** a skinned mesh with a cull distance of 5000 is 8000 cm from the camera
- **THEN** it is not drawn

#### Scenario: Large mesh reaching the camera

- **WHEN** a merged mesh with a cull distance of 5000 has a world AABB whose nearest point is 1000 cm from the camera while its centre is 30000 cm away
- **THEN** it is drawn

#### Scenario: Camera approaches

- **WHEN** the camera moves to within 5000 cm of a mesh with a cull distance of 5000
- **THEN** the mesh is drawn again

### Requirement: The camera query SHALL skip local lights beyond their cull distance

A point or spot light SHALL be left out of the camera render query when the distance from the camera to its position minus its effective radius exceeds its cull distance. A skipped light SHALL contribute no lighting and SHALL cast no shadow, and it SHALL NOT be ranked or budgeted for shadows. Directional lights SHALL ignore the cull distance.

#### Scenario: Far point light contributes nothing

- **WHEN** a point light with radius 750 and a cull distance of 5000 is 8000 cm from the camera
- **THEN** it contributes no lighting and renders no shadow map or tile

#### Scenario: Light whose volume reaches the camera

- **WHEN** a point light with radius 750 and a cull distance of 5000 is 5500 cm from the camera
- **THEN** it is kept and lights the scene

#### Scenario: Directional light ignores the cull distance

- **WHEN** a directional light has a cull distance of 100
- **THEN** it still lights the scene at any distance

### Requirement: Cull distance SHALL NOT remove shadow casters

Shadow-caster queries for a light's influence volume SHALL NOT apply any cull distance. A mesh renderable that is culled from the camera view by its own cull distance SHALL still cast shadows into the shadow map or atlas tile of any light whose volume contains it.

#### Scenario: Culled building still shadows a nearby light

- **WHEN** a building is culled from the camera view by its cull distance and a point light near the camera has the building in its caster set
- **THEN** the building's shadow from that light is still rendered

#### Scenario: Culled light casts nothing

- **WHEN** a point light is skipped by its cull distance
- **THEN** no shadow is rendered for it
