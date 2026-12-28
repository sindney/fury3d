# project-render-settings

## ADDED Requirements

### Requirement: Render settings SHALL persist and edit local-light shadow budget and atlas tuning

Local-light shadow settings SHALL be stored in the scene's sibling config file as the CVars `r.shadow.maxPoint` (shadow-casting point lights per frame; 0..16; default 4), `r.shadow.maxSpot` (shadow-casting spot lights per frame; 0..16; default 4), `r.shadow.dominantLight` (node name of the one directional light that casts shadows; empty means automatic selection by intensity), `r.shadow.mega` (shadow atlas on or off; default on), `r.shadow.atlasSize` (atlas edge in texels; only 1024, 2048, and 4096 are accepted; default 4096), and `r.shadow.updateInterval` (frames between scheduled tile refreshes; 0..64; default 8). Values outside the accepted range SHALL be rejected with an error naming the variable. A scene whose config omits these names SHALL load with the defaults. The Settings window's Shadows section SHALL expose all six, write the scene's config, and mark the scene dirty on edit.

#### Scenario: Defaults apply to a scene without shadow entries

- **WHEN** a scene whose config omits every `r.shadow.*` name is loaded
- **THEN** the point and spot budgets are 4, the dominant light is automatic, the atlas is on, the atlas size is 4096, and the update interval is 8

#### Scenario: Budget round-trips through the scene config

- **WHEN** `r.shadow.maxPoint` is set to 2 in the Settings window and the scene is saved and reloaded
- **THEN** the reloaded scene reports a point budget of 2 and renders at most 2 shadow-casting point lights

#### Scenario: Invalid value is rejected

- **WHEN** `r.shadow.atlasSize` is set to 3000
- **THEN** the write is rejected with an error naming `r.shadow.atlasSize` and the previous value stays in effect

#### Scenario: Atlas toggle is persisted

- **WHEN** `r.shadow.mega` is set to 0 in the Settings window and the scene is saved
- **THEN** the scene's config holds `r.shadow.mega` = `"0"` and the running session uses per-light shadow maps

#### Scenario: Dominant light round-trips through the scene config

- **WHEN** `r.shadow.dominantLight` is set to `DefaultSun` in the Settings window and the scene is saved and reloaded
- **THEN** the reloaded scene reports `DefaultSun` as the dominant light and only that directional light casts shadows
