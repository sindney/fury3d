## MODIFIED Requirements

### Requirement: The options menu SHALL expose real engine settings with persistence

One shared options document SHALL be reachable from both the main and pause menus, SHALL apply settings live, and SHALL persist them as described below. Minimum set: fps cap (60/90/144/uncapped), vsync (on/off), windowed resolution (1280x720 / 1920x1080 / 2560x1440 / 3840x2160 via `setSize` with camera-aspect + render-surface update), post-process master (on/off), SSAO (on/off), SSR (on/off, including ocean SSR), FXAA (on/off), shadows CSM (on/off), shadow quality (map size), shadow far, FOV (slider), mouse sensitivity (slider), and RHI selection. The engine's lack of planar reflections SHALL be represented by the SSR toggles; fullscreen SHALL NOT be offered (deferred: window recreate loses the GL context).

Options that are not engine-wide settings SHALL retain their plain-text key=value persistence (Lua `io`, `Projects/ocean/game_settings.cfg`) loaded at boot. Engine-wide rows (shadows CSM, shadow quality, shadow far, RHI selection) SHALL apply live and persist to the scene's sibling config file through `Scene.SetConfig` and `Scene.SaveConfig`, without rewriting the scene document (see `scene-config`). The RHI row SHALL apply at next launch and keep a restart-required hint. The demo SHALL NOT import a legacy cfg RHI value.

#### Scenario: Change fps cap live

- **WHEN** the user sets the fps cap to 60 in Options
- **THEN** the window's frame limit updates without restart
- **AND** the HUD FPS counter settles at the new cap
- **AND** the setting is present in the settings cfg file after leaving Options

#### Scenario: Change resolution live

- **WHEN** the user selects a new resolution in Options
- **THEN** the window and camera/render surface update without restart
- **AND** the selected resolution is restored on the next launch

#### Scenario: Engine-wide rows persist beside the scene

- **WHEN** the user toggles shadows CSM in Options
- **THEN** the running session follows the toggle
- **AND** the scene's sibling config file holds the new `r.csm` value after leaving Options
- **AND** neither the scene document nor the cfg file is rewritten for it

#### Scenario: RHI choice persists and applies at next launch

- **WHEN** the user changes RHI in Options
- **THEN** the active backend remains unchanged until restart
- **AND** the scene's sibling config file holds the new `r.rhi` value
- **AND** nothing is written to `game_settings.cfg`
