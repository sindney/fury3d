# mega-shadow-atlas

## ADDED Requirements

### Requirement: Local-light shadows SHALL be bounded by a per-frame budget

The renderer SHALL cast shadows from at most `r.shadow.maxPoint` point lights and `r.shadow.maxSpot` spot lights per frame (default 4 each, range 0..16). Every other point or spot light SHALL still contribute its unshadowed lighting. The budget SHALL apply in the clustered and per-light lighting paths and in both shadow storage modes. Directional lights SHALL NOT count against it.

#### Scenario: City exceeds the default budget

- **WHEN** the city scene with 9 shadow-casting point lights renders with the default budget
- **THEN** at most 4 point lights cast shadows that frame
- **AND** the other 5 point lights light the scene without shadows
- **AND** at most 24 point-shadow face passes are rendered

#### Scenario: Budget of zero

- **WHEN** `r.shadow.maxPoint` is 0
- **THEN** no point-light shadow map or tile is rendered and every point light is unshadowed

#### Scenario: Budget covers every light

- **WHEN** `r.shadow.maxPoint` is 16 in a scene with 9 shadow-casting point lights
- **THEN** all 9 point lights are budgeted and cast shadows

### Requirement: Budgeted local lights SHALL be ranked by projected screen size

The renderer SHALL score each shadow-casting point or spot light whose influence volume intersects the camera frustum by its clamped projected influence radius in pixels times its intensity, SHALL apply a sticky factor to lights that held a tile in the previous frame, and SHALL budget the highest-scoring lights up to each budget. Ties SHALL resolve deterministically. A light whose influence volume does not intersect the camera frustum, or that was skipped by its cull distance (see `render-cull-distance`), SHALL NOT be budgeted.

#### Scenario: Near light outranks far light

- **WHEN** two equal-intensity shadow-casting point lights are in view, one close to the camera and one far away
- **THEN** the near light is budgeted first

#### Scenario: Borderline lights do not swap every frame

- **WHEN** two lights have nearly equal scores and one held a tile in the previous frame
- **THEN** the incumbent keeps the slot while its sticky score stays above the challenger's

#### Scenario: Light outside the camera frustum

- **WHEN** a shadow-casting point light's influence volume does not intersect the camera frustum
- **THEN** it receives no tile and no shadow map is rendered for it

#### Scenario: Ranking follows the camera

- **WHEN** the camera moves so that a previously unbudgeted light becomes the largest on screen
- **THEN** the next frame budgets that light

### Requirement: Budgeted local-light shadows SHALL share one depth atlas

In atlas mode the renderer SHALL render every budgeted point and spot shadow into one `DEPTH24` 2D texture of `r.shadow.atlasSize` square texels. Each spot light SHALL occupy one square tile and each point light a 3x2 block of face tiles. Each tile SHALL reserve a gutter of 2 texels on every side, and the allocator SHALL pack the expanded rect so that neighbouring sampled tiles are at least 4 texels apart and no gutter extends outside the atlas. Each tile SHALL be rendered through the RHI viewport and scissor, and the atlas SHALL be bound once per frame for all local shadow rendering. No per-light shadow texture SHALL be allocated for local lights in this mode.

#### Scenario: One texture for all local shadows

- **WHEN** a frame in atlas mode budgets 4 point lights and 2 spot lights
- **THEN** all of their shadows are rendered into the single atlas texture
- **AND** the clustered lighting shader binds one shadow sampler

#### Scenario: Tiles do not overwrite each other

- **WHEN** two lights render into adjacent tiles
- **THEN** neither render modifies texels outside its own expanded rect

#### Scenario: Gutter stays inside the atlas

- **WHEN** a tile is packed against the atlas border
- **THEN** its gutter lies inside the atlas and is rendered with the tile

### Requirement: Atlas tiles SHALL be sized by rank tier

Tile size SHALL come from the light's tier: point face edges of 512, 256, or 128 and spot tile edges of 1024, 512, or 256, chosen from the light's clamped projected radius. The gutter is not part of the tier size. When the budgeted set does not fit the atlas, the allocator SHALL lower tiers, then repack, then drop the lowest-ranked light's tile. Expanded rects SHALL NOT overlap and SHALL NOT extend outside the atlas.

#### Scenario: Tier follows screen size

- **WHEN** a near point light and a far point light are both budgeted
- **THEN** the near light's faces are larger than the far light's faces

#### Scenario: Set does not fit a small atlas

- **WHEN** 4 point lights and 4 spot lights are budgeted at tier 0 with `r.shadow.atlasSize` = 1024
- **THEN** the allocator lowers tiers until the set fits
- **AND** no two expanded rects overlap

#### Scenario: Tier change forces a re-render

- **WHEN** a budgeted light's tier changes
- **THEN** it receives a tile of the new size and that tile is rendered that frame

### Requirement: Atlas sampling SHALL remap to the light's tile and clamp to its rendered rect

Shaders SHALL sample the atlas through the light's tile rect (origin and size in atlas UV of the sampled tile), map tile-local UV into atlas UV, and clamp the bilinear footprint to the tile's rendered rect (the sampled tile plus its gutter). UV or depth outside the sampled tile SHALL read as lit. Each tile's gutter SHALL be rendered with a projection widened so that the nominal frustum lands on the sampled tile, so a fetch at the tile edge reads caster depth and never a neighbouring tile or the cleared default.

#### Scenario: No bleed at a tile edge

- **WHEN** a shadowed surface lies at the edge of a light's tile and the neighbouring tile holds different depth
- **THEN** the fetch reads only texels inside the light's own rendered rect

#### Scenario: Edge fetch reads caster depth

- **WHEN** a caster crosses the edge of a light's projection and a shadowed surface lies at the tile edge
- **THEN** the edge fetch reads the caster's depth from the gutter
- **AND** the surface is shadowed rather than lit by the cleared default

#### Scenario: Outside the light's projection

- **WHEN** a surface projects outside the light's sampled tile
- **THEN** it is lit

#### Scenario: Atlas matches per-light maps

- **WHEN** the same scene renders in atlas mode and in per-light mode with budgets large enough to cover every light
- **THEN** the two images agree within the established rendering comparison tolerance

### Requirement: Point-light atlas shadows SHALL use six perspective faces per light

Each budgeted point light SHALL render its six 90-degree faces into the 3x2 block using the existing face basis and linear distance depth. The shader SHALL select the face from the light-to-surface direction and fetch that face's tile. The compare and bias SHALL match the existing point shadow compare.

#### Scenario: Occluder in any direction

- **WHEN** an occluder stands between a point light and a surface in any of the six face directions
- **THEN** the surface is shadowed

#### Scenario: Face boundary

- **WHEN** a surface lies on the boundary between two faces of the same point light
- **THEN** the result comes from the selected face's own depth with no texels read from the other face

### Requirement: Atlas tiles SHALL keep their position and refresh on a schedule

A budgeted light SHALL keep its tile rect while it stays budgeted at the same tier. A tile SHALL be re-rendered when it is newly allocated or re-tiered, when the light's shadow state changes, when its caster set changes or contains a skinned caster, or when its age reaches `r.shadow.updateInterval` frames. Forced refreshes SHALL always run. Interval refreshes SHALL be limited to `ceil(tiles / interval)` per frame, highest score first. A light that is not refreshing SHALL skip caster resolution and tile rendering and SHALL sample its existing tile.

#### Scenario: Static scene spreads refresh work

- **WHEN** 8 tiles hold static lights with `r.shadow.updateInterval` = 8
- **THEN** about one tile is re-rendered per frame
- **AND** every tile is re-rendered within 8 frames

#### Scenario: Light moves

- **WHEN** a budgeted light's transform changes
- **THEN** its tile is re-rendered that frame and other tiles are not

#### Scenario: Skinned caster under a light

- **WHEN** a budgeted light's caster set contains a skinned mesh
- **THEN** its tile is re-rendered every frame

#### Scenario: Interval of zero

- **WHEN** `r.shadow.updateInterval` is 0
- **THEN** every budgeted tile is re-rendered every frame

#### Scenario: Light leaves the budget

- **WHEN** a light that held a tile is no longer budgeted
- **THEN** it renders unshadowed, its tile rect is not sampled, and the tile returns to the allocator

### Requirement: Atlas rendering SHALL clear only the tile being refreshed

The atlas SHALL be bound without a whole-attachment clear while it holds cached tiles. Each refreshing tile SHALL be cleared to depth 1.0 by a depth-only draw confined to the tile's expanded rect (sampled tile plus gutter). A newly created atlas SHALL be cleared once in full before use.

#### Scenario: Refresh does not disturb a neighbour

- **WHEN** one of two tiles is refreshed
- **THEN** the other tile's depth, including its gutter, is unchanged

#### Scenario: First frame

- **WHEN** the atlas is created
- **THEN** it is cleared in full before any tile is rendered

### Requirement: Exactly one directional light SHALL cast shadows per frame

The renderer SHALL cast shadows from exactly one directional light per frame, chosen among directional lights with shadows enabled:

1. the light named by `r.shadow.dominantLight`, when that name resolves to exactly one such light;
2. otherwise the only shadow-casting directional light, when there is exactly one;
3. otherwise the highest-intensity shadow-casting directional light, with ties going to the first in the frame's light order.

In case 3 the renderer SHALL log an error once per distinct scene state, naming the winner, the number of shadow-casting directional lights, and the setting to set. When the setting names a light that does not resolve (node missing, not a directional light, shadows disabled, or two lights share the name), the renderer SHALL log an error naming the problem and apply rules 2 and 3. Every other directional light SHALL light without shadows. The chosen light's cascades SHALL render every frame and SHALL NOT be budgeted or throttled. The setting SHALL hold a single name, so at most one light can be selected as dominant.

#### Scenario: Explicit selection decides

- **WHEN** two directional lights cast shadows with different intensities and `r.shadow.dominantLight` names the lower-intensity one
- **THEN** only the named light casts shadows
- **AND** no error is logged

#### Scenario: Single sun is dominant by default

- **WHEN** exactly one directional light casts shadows and `r.shadow.dominantLight` is empty
- **THEN** that light casts shadows
- **AND** nothing is logged

#### Scenario: Intensity decides and the error is logged

- **WHEN** two directional lights with different intensities cast shadows and `r.shadow.dominantLight` is empty
- **THEN** the higher-intensity light casts shadows
- **AND** one error is logged naming the winner, the count, and `r.shadow.dominantLight`

#### Scenario: Equal intensity

- **WHEN** two directional lights with equal intensity cast shadows and `r.shadow.dominantLight` is empty
- **THEN** the first in the frame's light order casts shadows

#### Scenario: Unresolved name

- **WHEN** `r.shadow.dominantLight` names a node that does not exist
- **THEN** one error is logged naming the unresolved setting
- **AND** the highest-intensity shadow-casting directional light casts shadows

#### Scenario: Only one light can be selected

- **WHEN** `r.shadow.dominantLight` is set to a light's name
- **THEN** that light is the only dominant light, whatever the other directional lights' intensities are

#### Scenario: Error repeats only when the set changes

- **WHEN** the scene renders many frames with the same ambiguous set of shadow-casting directional lights
- **THEN** the error is logged once
- **AND** it is logged again after a second shadow-casting directional light is added

### Requirement: The shadow atlas SHALL be gated per backend

Atlas mode SHALL be active when `r.shadow.mega` is 1 and the backend is Vulkan, Metal, or WebGPU. OpenGL SHALL use per-light shadow maps with the budget and dominance rules applied and SHALL log the active mode once. `r.shadow.mega` = 0 SHALL select per-light maps on any backend. The atlas render and sample mechanism SHALL be the same on every backend, with no backend-specific sampling path.

#### Scenario: OpenGL stays on per-light maps

- **WHEN** the city scene renders on OpenGL with the default budget
- **THEN** at most 4 point lights render cube shadow maps and no atlas texture is created

#### Scenario: Modern backends default to the atlas

- **WHEN** the city scene renders on Metal, Vulkan, or WebGPU with default settings
- **THEN** atlas mode is active

#### Scenario: Atlas disabled by setting

- **WHEN** `r.shadow.mega` is 0 on Metal
- **THEN** budgeted lights render per-light shadow maps

### Requirement: Shadow atlas planning SHALL stay on the game thread

Tile assignment, ranking, and refresh decisions SHALL be computed on the game thread during gather and SHALL travel in the frame packet as tile rects, matrices, and caster lists. The render thread SHALL NOT read scene state for shadow planning. The atlas texture SHALL be owned by the pipeline on the render thread. Changing `r.shadow.atlasSize` SHALL recreate the texture and invalidate every tile.

#### Scenario: Light deleted while a frame is in flight

- **WHEN** a light node is deleted on the game thread while the render thread executes a packet
- **THEN** the render thread completes the frame from packet data without touching scene state

#### Scenario: Atlas size changes at runtime

- **WHEN** `r.shadow.atlasSize` changes while the scene is running
- **THEN** the atlas is recreated, every tile is re-rendered, and no stale tile rect is sampled

### Requirement: The renderer SHALL report shadow budget and atlas state

The pipeline SHALL expose, per frame, the budgeted lights with their tier and tile age, the number of tiles refreshed, and the number of shadow-casting lights that were not budgeted. The Profiler SHALL display these values.

#### Scenario: City frame in the Profiler

- **WHEN** the city scene renders with the default budget and the Profiler is open
- **THEN** it lists the budgeted street lights with tier and tile age, the refresh count, and the number of casting lights that were not budgeted
