## RENAMED Requirements

- FROM: `### Requirement: The Profiler Shadows tab SHALL iterate every shadow-casting light in the scene`
- TO: `### Requirement: The Profiler GBuffer shadow section SHALL iterate every shadow-casting light in the scene`
- FROM: `### Requirement: The Profiler Shadows tab SHALL provide a light-selector dropdown`
- TO: `### Requirement: The Profiler GBuffer shadow section SHALL provide a light-selector dropdown`
- FROM: `### Requirement: The Profiler Shadows tab SHALL host the Cascaded Shadow Maps toggle`
- TO: `### Requirement: The Settings window SHALL host the Cascaded Shadow Maps toggle`

## MODIFIED Requirements

### Requirement: The Profiler GBuffer shadow section SHALL iterate every shadow-casting light in the scene

`EditorWindows.cpp` SHALL render the shadow-debug section inside the Profiler GBuffer tab after the existing GBuffer previews. It SHALL NOT look up textures by hardcoded keys (`"1024*1024*0*depth24*2d"`, `"512*512*0*depth24*cube"`, `"1024*1024*4*depth24*2d_array"`). Instead, it SHALL:

1. Walk every `SceneNode` that has a `Light` component (a recursive `Scene::Active->GetRootNode()` traversal), filter to those whose `Light::GetCastShadows() == true`, and sort by `LightType` (directional first, then point, then spot) for stable display order.
2. Render a section for the currently selected light. Each section renders `ImGui::Text("Shadow - <LightType> <node->GetName()>")` followed by the appropriate preview (single 2D image for non-CSM directional, 2x2 grid for directional CSM, single 2D for spot, 3x2 cube-face grid for point lights).
3. If the selected light's `GetLastShadowTexture` returns nullptr (for example, it was culled this frame), render `"(no shadow map this frame)"`.
4. If zero lights cast shadows, render `"(no shadow-casting lights)"` and skip the rest of the shadow section without hiding the GBuffer previews.
5. For point lights, use the light's actual `node->GetWorldPosition()` to build the six cube-face `LookAt` matrices.

#### Scenario: Sun and one point light both appear in the picker

- **WHEN** the active scene contains a directional `Sun` light and a point `Lamp` light with `castShadows = true`, and no others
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

- **WHEN** a point light at world position `(5, 10, -3)` casts shadows
- **THEN** the six cube-face blit matrices are built from `Vector4(5, 10, -3, 1)`

### Requirement: The Profiler GBuffer shadow section SHALL provide a light-selector dropdown

When more than one shadow-casting light exists, the GBuffer shadow section SHALL render an `ImGui::BeginCombo` at the top of that section. The combo SHALL list one entry per shadow-casting light, labelled `<LightType> - <node->GetName()>`, in the same sorted order as the picker walk. There is no "All lights" entry. The selection SHALL default to the first light and persist for the editor session. The combo SHALL be hidden when zero or one shadow-casting light exists; exactly one light renders directly with no picker. Hiding and reopening the Profiler or switching between GBuffer and another tab SHALL NOT reset the selection.

#### Scenario: Default shows the first shadow-casting light

- **WHEN** the editor opens the GBuffer tab and the scene has three shadow-casting lights
- **THEN** the dropdown reads the first light's entry
- **AND** only that light's shadow section renders below the GBuffer previews

#### Scenario: Selecting a light filters the preview

- **WHEN** the user picks `POINT - Lamp`
- **THEN** only the Lamp shadow preview renders
- **AND** the directional and spot shadow previews do not render

#### Scenario: Selection persists across tab switches

- **WHEN** the user picks `DIRECTIONAL - Sun`, switches to Perf, and returns to GBuffer
- **THEN** the dropdown still reads `DIRECTIONAL - Sun`
- **AND** only the Sun shadow preview renders

#### Scenario: Dropdown is hidden with a single light

- **WHEN** the active scene has exactly one shadow-casting light
- **THEN** no dropdown is rendered
- **AND** that light's section renders as the only shadow content

#### Scenario: Combo selection survives a null frame texture

- **WHEN** the selected light has no shadow texture for the current frame
- **THEN** its section renders `(no shadow map this frame)` and does not crash or reset the selection

### Requirement: The Settings window SHALL host the Cascaded Shadow Maps toggle

The Settings window SHALL render the CSM checkbox using the same setter as the `r.csm` console variable and the engine's CSM default. Toggling the checkbox updates `PipelineSwitch::CASCADED_SHADOW_MAP` for subsequent frames. The Profiler GBuffer shadow section SHALL NOT render a separate CSM toggle.

#### Scenario: Toggling CSM flips the engine switch

- **WHEN** the user unchecks `Cascaded Shadow Map (CSM)` in Settings
- **THEN** `Pipeline::Active->IsSwitchOn(PipelineSwitch::CASCADED_SHADOW_MAP)` returns false on the next frame
- **AND** subsequent directional shadow draws use the single 2D shadow map

#### Scenario: Console and Settings checkbox share state

- **WHEN** the user enters `r.csm 0` and then opens Settings
- **THEN** the CSM checkbox is unchecked
- **AND** checking it applies the same state as `r.csm 1`
