## REMOVED Requirements

### Requirement: CVar overrides SHALL use a versioned JSON settings store
**Reason**: The global `Saved/Config/Console.json` store is replaced by the scene's sibling config file; there is no global persisted CVar store.
**Migration**: Store engine-wide settings in the scene's sibling config file (see `scene-config`). Editor UI state stays in `imgui.ini`.

### Requirement: Settings SHALL use one generic console-owned startup pipeline
**Reason**: Startup application is now driven by the config layers, the boot scene's config, and the rebuild on scene load, not by a global settings file.
**Migration**: `config-layers` and `scene-config` define the layers, the boot config read and the scene-load rebuild. The `settings` set source is replaced by the layer sources in `runtime-console`.

### Requirement: Startup-read-only CVars SHALL accept startup sources but reject runtime changes
**Reason**: The behaviour moves out of the deleted settings layer; startup-read-only variables still exist but their sources are command line, environment and scene config.
**Migration**: See `scene-config` for the startup-read-only resolution chain and `runtime-console` for the registry flag.

### Requirement: Startup-read-only options SHALL support explicit next-run persistence
**Reason**: `console.setstartup` and `Console.SetStartup` wrote the global store, which no longer exists.
**Migration**: Startup-read-only values are edited in the editor Settings panel (restart-gated) or directly in the scene's sibling config file.

### Requirement: Interactive runtime edits SHALL autosave atomically
**Reason**: Console and code writes are live-only; nothing is autosaved.
**Migration**: Persisted values come from the editor Settings panel, the Lua scene config API, or direct edits of the scene document.

### Requirement: Users SHALL be able to save, reload, and reset overrides through the console
**Reason**: With no global store there is nothing for `console.save`, `console.reload` or `console.reset` to act on.
**Migration**: Remove the commands and their call sites; edit the scene's sibling config file instead.

### Requirement: Automated and offline execution SHALL isolate settings side effects
**Reason**: No settings file is read or written by any execution mode.
**Migration**: Automation no longer needs a redirected settings path; `FURY_CONSOLE_CONFIG` is removed.
