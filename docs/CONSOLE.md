# Console and configuration

Fury's console registry provides typed variables (CVars) for engine settings and commands for actions such as diagnostics. Enter a variable name to see its current value and source. Enter a name and value to change a runtime variable for the current session. The [generated console API](CONSOLE_API.md) lists the available names, types, defaults and flags.

Press backtick to open the console overlay in `fury` or focus the Console window in `furye`. Use Up and Down to browse suggestions or history, Tab or Enter to accept a suggestion, and Enter to run the completed line. Escape closes the game overlay. Both consoles mirror engine logs in bounded 4,096-line buffers. `furye` also evaluates input as Lua when the native dispatcher does not recognize it.

```text
console.list r.csm shadow
help r.csm.mapsize
r.csm.mapsize
r.csm.mapsize 4096
```

## Config layers

Each CVar takes the value from its highest-priority applicable source. Layers are listed from lowest to highest priority.

| Layer | Source |
| --- | --- |
| Registry default | Default declared in code |
| Engine base | `Resource/Config/BaseEngine.json` |
| Project default | `Config/DefaultEngine.json` |
| Launch default | `Engine.run` options such as `rhi` and `render_thread` |
| Scene | Sibling `<scene stem>.config.json` |
| Editor only | `Resource/Config/BaseEditor.json`, then `Config/DefaultEditor.json`, then `imgui.ini` CVar values |
| Environment | Supported environment variables such as `FURY_RHI` and `FURY_RENDER_THREAD` |
| Command line | Supported launcher flags such as `--rhi` and `--render-thread` |
| Live writes | Code, then the console |

The engine reads `Config/DefaultEngine.json` and `Config/DefaultEditor.json` relative to its working directory. Both are optional. The editor layers override scene config for the names they specify. Only names listed in an editor layer file can take an editor CVar value from `imgui.ini`.

To give `Projects/ocean/ocean_island.bin` its own settings, put this in `Projects/ocean/ocean_island.config.json`. The default layer files use the same schema.

```json
{
  "version": 1,
  "variables": {
    "r.csm.mapsize": "4096",
    "r.renderthread": "1"
  }
}
```

Names are case-insensitive and values are JSON strings. Invalid entries produce warnings and are skipped. When the scene config is saved, it preserves unknown names and invalid string values for later correction.

Loading a scene rebuilds the runtime layers and clears live overrides from the previous scene. Scene config reads prefer a loose sibling file, then look inside the mounted pak. `Scene.SaveConfig()` writes only the loose sibling.

### Persist a change

Use **Settings → Project** and save the scene in the editor, edit the JSON directly, or use the scene API from Lua. Use `Config/DefaultEngine.json` for defaults shared by scenes. Move overrides from older `Saved/Config/Console.json` files into the appropriate scene or default layer.

```lua
local scene = assert(Scene.GetActive())
assert(scene:SetConfig("r.csm.mapsize", "4096"))
assert(Scene.SaveConfig())
```

`Console.Execute("r.csm.mapsize 4096")` applies the same runtime setting for the session. `Console.Get` reads the active value, while `scene:GetConfig` reads the scene's stored value. See [Lua scripting](LUA.md) for return values and console output APIs.

### Startup-only values

`r.rhi` and `r.renderthread` apply at startup. The editor reads the startup scene passed on its command line. When an open scene requests a different value, Settings offers to save and restart the editor. Lua games use `Scene.ReadConfig(path)` and `Console.SetStartup(name, value)` before `Engine.run`. See [BootConfig.lua](../examples/BootConfig.lua) for the bootstrap used by the examples and [CLI flags](CLI.md#rhi-backend-selection) for per-launch overrides.

## Live stats and snapshot dumps

`stat` commands toggle session-only panels that stack in the upper-left of the game viewport or editor Viewport. Repeat a command to close its panel. These commands require a GUI. `dump` commands write one-shot snapshots to the engine log.

| Command | Output |
| --- | --- |
| `stat rendering` | FPS, game and render CPU time, draw calls, primitives and passes |
| `stat streaming` | Pool usage, queues and residency counters |
| `stat pak` | Mounted archives and entry totals |
| `stat engine` | Active-scene object and resource counts |
| `stat memory` | Memory tracked by the texture, streaming, loader and scene systems |
| `dump memory` | Deduplicated active-scene asset memory |
| `dump streaming` | Pools and per-asset residency, desired detail and failures |
| `dump pak` | One summary per mounted archive |
| `dump cluster` | Clustered lighting, geometry LOD and visibility-buffer counters |

Memory, streaming and pak dumps also work in headless `fury exec` scripts. `dump cluster` requires an active scene and render pipeline. See [Geometry cluster LOD](CLUSTER_LOD.md) for backend details and [GPU capture](GFXRECON.md) for replayable frame captures.

The editor Profiler's Perf tab shows the FPS plot and copyable metrics. Its GBuffer tab shows render targets and per-light shadow previews. Use `stat streaming` for live pool metrics and `dump streaming` for per-asset details.

## Updating the generated files

`Resource/Config/layers.json` maps registry groups to the engine and editor base files. After changing registry metadata or the group mapping, run `./fury --console-doc ../docs/CONSOLE_API.md` from `examples/` to regenerate the API reference and both base files. Use the `Config/Default*.json` files for hand-edited defaults. See [CLI generation options](CLI.md#console-and-gpu-capture).
