# shadow-debug-per-light

## MODIFIED Requirements

### Requirement: `Pipeline` SHALL track per-light shadow maps by `SceneNode` identity

`Pipeline` SHALL own a `std::unordered_map<SceneNode*, Texture::Ptr> m_LastShadowTextures` (keyed by the light's `SceneNode*` raw pointer — the editor only iterates lights that already exist on the render query, so the lifetime is the scene lifetime). The map SHALL be replaced with the frame's shadow map set when that frame's results arrive (`Pipeline::UpdateShadowTextureCache`), so a light that holds no shadow map or atlas tile in that frame has no entry. A public `Texture::Ptr GetLastShadowTexture(const SceneNode& lightNode) const` accessor SHALL return the entry for the given light, or `nullptr` if the light holds no shadow map or atlas tile this frame.

#### Scenario: Map holds only the current frame's shadow maps

- **WHEN** a frame's results arrive and the previous frame left entries in `m_LastShadowTextures`
- **THEN** the map holds exactly the lights that hold a shadow map or atlas tile in that frame
- **AND** a light that stopped casting shadows or lost its budget slot has no entry

#### Scenario: GetLastShadowTexture returns the per-frame texture

- **WHEN** a directional light at `node` casts shadows this frame
- **THEN** `Pipeline::Active->GetLastShadowTexture(*node)` returns the cascaded or 2D shadow texture for `node` for the duration of the frame

#### Scenario: GetLastShadowTexture returns null when no shadow was drawn

- **WHEN** a light's `CastShadows == false`
- **THEN** `Pipeline::Active->GetLastShadowTexture(*node)` returns `nullptr` for that node

#### Scenario: Cached atlas tile is still reported

- **WHEN** a budgeted point light holds an atlas tile that was not re-rendered this frame
- **THEN** `Pipeline::Active->GetLastShadowTexture(*node)` returns the atlas texture for that frame

### Requirement: The rendered shadow map SHALL reach `m_LastShadowTextures` through the frame result

The shadow maps drawn by `Draw{Dir,Point,Spot,Cascaded}LightShadowMap` SHALL be recorded in the frame packet's `shadowResults[lightIndex].texture` and carried to the game thread in the frame result, keyed by the light's node key. `Pipeline::UpdateShadowTextureCache` SHALL map those entries into `m_LastShadowTextures[&lightNode]`. In atlas mode the frame result SHALL carry the atlas texture as `shadowResults[lightIndex].texture` together with the light's tile rect, and a public accessor SHALL return that rect for a light (an empty rect in per-light mode).

#### Scenario: DrawDirLightShadowMap records the 2D shadow texture

- **WHEN** `DrawDirLightShadowMap(...)` returns `(tex, matrix)`
- **THEN** `m_LastShadowTextures[&node] == tex` for that frame

#### Scenario: DrawPointLightShadowMap records the cube shadow texture

- **WHEN** `DrawPointLightShadowMap(...)` returns `(cubeTex, matrix)`
- **THEN** `m_LastShadowTextures[&node] == cubeTex` for that frame

#### Scenario: DrawCascadedShadowMap records the 2D-array shadow texture

- **WHEN** `DrawCascadedShadowMap(...)` returns `(arrayTex, matrices)`
- **THEN** `m_LastShadowTextures[&node] == arrayTex` for that frame

#### Scenario: Atlas mode records the atlas and the tile rect

- **WHEN** a budgeted point light holds an atlas tile this frame
- **THEN** `m_LastShadowTextures[&node]` is the atlas texture
- **AND** the rect accessor returns that light's 3x2 face block

### Requirement: A rendered shadow map SHALL NOT be reused while a frame result or preview retains it

Shadow-map temporaries SHALL be returned to the `Texture` temporary pool at the end of their rendering passes. The pool SHALL only re-lease a texture when it is its sole remaining owner. Frame packets, frame results, the game-thread cache, and queued editor previews SHALL retain shared ownership for as long as they need the contents. Direct ImGui images SHALL retain the texture in their packet as well as storing its raw ID. This requirement SHALL hold regardless of how many frames elapse before a preview runs. The shadow atlas is pipeline-owned and persistent rather than a temporary: it SHALL NOT be returned to the temporary pool, and its contents SHALL remain valid across frames for as long as a light's tile record exists.

#### Scenario: The editor samples the map it was given

- **WHEN** a frame renders a light's shadow map and the editor queues a preview job for it
- **THEN** the texture still holds that light's shadow map when the preview job runs, including when results arrive two or more frames later
- **AND** it was not re-rendered as another light's map in between

#### Scenario: Atlas tile survives until its preview runs

- **WHEN** the editor queues a preview for a budgeted light's atlas tile and the tile is not re-rendered for several frames
- **THEN** the atlas still holds that light's tile when the preview runs

### Requirement: The Profiler GBuffer shadow section SHALL iterate every shadow-casting light in the scene

`EditorWindows.cpp` SHALL render the shadow-debug section inside the Profiler GBuffer tab after the existing GBuffer previews. It SHALL NOT look up textures by hardcoded keys (`"1024*1024*0*depth24*2d"`, `"512*512*0*depth24*cube"`, `"1024*1024*4*depth24*2d_array"`). Instead, it SHALL:

1. Walk every `SceneNode` that has a `Light` component (a recursive `Scene::Active->GetRootNode()` traversal), filter to those whose `Light::GetCastShadows() == true`, and sort by `LightType` (directional first, then point, then spot) for stable display order.
2. Render a section for the currently selected light. Each section renders `ImGui::Text("Shadow - <LightType> <node->GetName()>")` followed by the appropriate preview (single 2D image for non-CSM directional, 2x2 grid for directional CSM, single 2D for spot, 3x2 cube-face grid for point lights). In atlas mode the preview SHALL show the selected light's tile region cropped from the atlas (the 3x2 face block for a point light, the tile for a spot light), and the section SHALL also offer a whole-atlas view.
3. If the selected light's `GetLastShadowTexture` returns nullptr (for example, it was culled this frame, or it was not budgeted), render `"(no shadow map this frame)"`.
4. If zero lights cast shadows, render `"(no shadow-casting lights)"` and skip the rest of the shadow section without hiding the GBuffer previews.
5. For point lights in per-light mode, use the light's actual `node->GetWorldPosition()` to build the six cube-face `LookAt` matrices.

#### Scenario: Sun and one point light both appear in the picker

- **WHEN** the active scene contains a directional `Sun` light and a point `Lamp` light with `cast_shadows = true`, and no others
- **THEN** the GBuffer shadow picker lists `DIRECTIONAL - Sun` and `POINT - Lamp`
- **AND** no hardcoded texture lookup is performed

#### Scenario: Lights with castShadows false are excluded

- **WHEN** the scene has three point lights and only one casts shadows
- **THEN** the picker lists exactly that one light
- **AND** shadow queries for the other lights are skipped

#### Scenario: Empty scene preserves GBuffer previews

- **WHEN** the GBuffer tab is visible and the active scene has no shadow-casting lights
- **THEN** the shadow section renders `(no shadow-casting lights)`
- **AND** the existing GBuffer previews remain visible

#### Scenario: Directional CSM renders the array grid

- **WHEN** a directional light casts shadows and CSM is enabled
- **THEN** its shadow section renders the active cascade slices through `EditorBlitArrayShader`

#### Scenario: Point cube blit uses the light world position

- **WHEN** a point light at world position `(5, 10, -3)` casts shadows in per-light mode
- **THEN** the six cube-face blit matrices are built from `Vector4(5, 10, -3, 1)`

#### Scenario: Atlas preview shows the light's tile

- **WHEN** a budgeted point light holds an atlas tile and is selected in the picker
- **THEN** the preview shows that light's 3x2 face block cropped from the atlas

#### Scenario: Unbudgeted light reports no shadow map

- **WHEN** a shadow-casting point light is not budgeted this frame and is selected in the picker
- **THEN** its section renders `(no shadow map this frame)`
