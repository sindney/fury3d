## MODIFIED Requirements

### Requirement: The options menu SHALL expose real engine settings with persistence

One shared options document SHALL be reachable from both the main and pause menus, SHALL apply settings live, and SHALL persist them as described below. Minimum set: fps cap (60/90/144/uncapped), vsync (on/off), windowed resolution (1280x720 / 1920x1080 / 2560x1440 / 3840x2160 via `setSize` with camera-aspect + render-surface update), post-process master (on/off), SSAO (on/off), SSR (on/off, including ocean SSR), FXAA (on/off), shadows CSM (on/off), shadow quality (map size), shadow far, FOV (slider), mouse sensitivity (slider), and RHI selection. The engine's lack of planar reflections SHALL be represented by the SSR toggles; fullscreen SHALL NOT be offered (deferred: window recreate loses the GL context).

Except for RHI, these options SHALL retain their plain-text key=value persistence (Lua `io`, `Projects/ocean/game_settings.cfg`) loaded at boot in this change. The RHI choice SHALL use the shared JSON CVar settings store through `Console.SetStartup("r.rhi", value)`, apply only at next launch, and no longer be written to the private key=value file. If shared JSON has no RHI override, the demo SHALL import a legacy cfg RHI value once rather than silently discarding the user's prior choice.

#### Scenario: Change fps cap live

- **WHEN** the user sets the fps cap to 60 in Options
- **THEN** the window's frame limit updates without restart
- **AND** the HUD FPS counter settles at the new cap
- **AND** the setting is present in the settings cfg file after leaving Options

#### Scenario: Change resolution live

- **WHEN** the user selects a new resolution in Options
- **THEN** the window and camera/render surface update without restart
- **AND** the selected resolution is restored on the next launch

#### Scenario: RHI selection uses next-run CVar persistence

- **WHEN** the user changes RHI in Options
- **THEN** the active backend remains unchanged until restart
- **AND** the selected value is stored as `r.rhi` in shared JSON rather than written to `game_settings.cfg`
- **AND** the next launch resolves that value through the startup-read-only CVar

#### Scenario: Legacy RHI value migrates once

- **GIVEN** the legacy cfg contains an RHI choice and shared JSON has no `r.rhi` override
- **WHEN** the updated demo starts
- **THEN** the legacy choice is imported into the shared next-run settings store
- **AND** unrelated cfg options remain intact

#### Scenario: Settings survive a restart

- **WHEN** the user changes settings, exits, and relaunches the demo
- **THEN** the persisted settings are applied at boot and shown as the current values in Options
