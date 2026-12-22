# rhi-selection

## Purpose

Startup selection of the active RHI backend: the resolution chain across CLI arg, environment, Lua option, shared JSON CVar setting, editor ini, and platform default; the per-platform backend support matrix; OpenGL fallback on backend failure; editor and packaged-game UI exposure; and headless CLI paths that ignore selection.
## Requirements
### Requirement: The RHI backend SHALL be selectable at startup through a defined resolution chain

The active backend SHALL be resolved at engine startup through the config layers, first source winning: `--rhi=<backend>` CLI arg, `FURY_RHI` environment variable, the boot scene's config value for `r.rhi`, a per-launch default override (the Lua `Engine.run` option `rhi = "<backend>"`), `Config/DefaultEngine.json`, `Resource/Config/BaseEngine.json`, platform default (`opengl`). Native backend names SHALL be `opengl`, `vulkan`, `metal`, and `webgpu`, subject to the runtime/editor/platform support matrix. An unrecognized or unsupported value SHALL log a warning and resolve to the platform default. There SHALL be no runtime switching; changing the backend takes effect on next launch. There SHALL be no editor ini or global settings source.

`r.rhi` SHALL be a registered startup-read-only string CVar with platform-matrix validation and generated documentation. The layers SHALL feed the same CVar before device creation; the boot scene's config is applied by the game script through `Console.SetStartup` before `Engine.run`, or by the editor launcher for a scene argument. Runtime code/console writes SHALL be rejected. The active backend after any fallback SHALL remain available through the existing active-backend query.

#### Scenario: CLI arg wins

- **WHEN** the engine launches with `--rhi=vulkan` while the boot scene's config says `opengl`
- **THEN** the Vulkan backend is selected and the log names the chosen backend and its source (CLI arg)

#### Scenario: Native runtime selects WebGPU

- **WHEN** `fury` launches with `--rhi=webgpu` on a supported host with the backend compiled in
- **THEN** WebGPU is selected before device creation and the active-backend query reports `webgpu`

#### Scenario: Boot scene config selects the backend

- **WHEN** a game script applies a boot scene config containing `r.rhi` = `"metal"` on a supported macOS build and no higher-priority source is present
- **THEN** Metal is selected before device creation
- **AND** querying `r.rhi` reports the scene source

#### Scenario: Project default selects the backend

- **WHEN** `Config/DefaultEngine.json` contains `r.rhi` = `"vulkan"` on a supported build and no higher-priority source is present
- **THEN** Vulkan is selected before device creation

#### Scenario: Scene config beats the script's default override

- **GIVEN** `Engine.run` passes `rhi = "opengl"` as a default override
- **WHEN** the boot scene's config has `r.rhi` = `"metal"` and it is applied before `Engine.run`
- **THEN** Metal is selected

#### Scenario: Runtime CVar write is rejected

- **GIVEN** startup has completed
- **WHEN** the user enters `r.rhi vulkan`
- **THEN** the command reports that `r.rhi` is startup-read-only
- **AND** the active backend and current CVar value do not change

#### Scenario: Default is OpenGL

- **WHEN** the engine launches with no rhi specified anywhere
- **THEN** the OpenGL backend is selected

#### Scenario: Unknown value falls to default

- **WHEN** the engine launches with `--rhi=dx12`
- **THEN** a warning is logged naming the unsupported value and the OpenGL backend is selected

### Requirement: Each platform SHALL expose a defined backend support matrix

The supported/selectable native runtime backends SHALL be: Windows `opengl, vulkan, webgpu`; macOS `opengl, vulkan, metal, webgpu`; Linux `opengl, vulkan`. Native editor backends SHALL remain Windows `opengl, vulkan` and macOS `opengl, vulkan, metal`; WebGPU is runtime-only in this change. Game UIs SHALL list only the current executable/platform's compiled-in backends, and the editor SHALL list only editor-supported backends. A backend compiled out via CMake (`FURY_RHI_VULKAN=OFF`, `FURY_RHI_METAL=OFF`, `FURY_RHI_WEBGPU=OFF`) SHALL be treated as unsupported.

#### Scenario: macOS editor lists three backends

- **WHEN** the editor settings RHI dropdown opens on macOS with all existing editor backends compiled in
- **THEN** it offers exactly `opengl`, `vulkan`, and `metal`

#### Scenario: Windows runtime includes WebGPU

- **WHEN** the runtime supported-backend query runs on Windows with WebGPU compiled in
- **THEN** it offers exactly `opengl`, `vulkan`, and `webgpu`

#### Scenario: Editor rejects runtime-only WebGPU

- **WHEN** `furye` receives `--rhi=webgpu`
- **THEN** it logs that WebGPU is unsupported for the editor and resolves to the platform default

### Requirement: A failed backend SHALL fall back to OpenGL with a logged error

After device and swapchain creation, the selected backend SHALL run a basic probe (create a texture, create a trivial pipeline, clear and present one frame). Any failure in device creation, surface creation, or the probe SHALL log the error and re-initialize with the OpenGL backend. Fallback SHALL NOT occur silently.

#### Scenario: Vulkan init failure falls back

- **WHEN** `--rhi=vulkan` is requested on a machine whose Vulkan driver fails device creation
- **THEN** the error is logged with the failing step, and the engine continues with the OpenGL backend in the same launch

#### Scenario: Probe failure falls back

- **WHEN** the probe frame cannot be presented on the selected backend
- **THEN** the failure is logged and the engine falls back to OpenGL

### Requirement: The editor SHALL expose the RHI choice as a persisted settings option

The editor's Project Settings SHALL offer an RHI dropdown backed by the open scene's config value for `r.rhi`, containing only editor-supported compiled-in backends and excluding runtime-only WebGPU. The choice applies at next launch. When the scene's value differs from the running backend, the dropdown SHALL be disabled with a tooltip saying a restart is needed, and the editor SHALL offer a restart (see `scene-config`). A scene containing `r.rhi=webgpu` SHALL be shown as unsupported by the current editor rather than silently rewriting the setting.

#### Scenario: Editor option persists with the scene

- **WHEN** the user selects `metal` in Project Settings, saves the scene, restarts the editor with that scene, and reopens Project Settings
- **THEN** the dropdown shows `metal` and the Metal backend is active

#### Scenario: Mismatched scene is restart-gated

- **WHEN** a scene whose config selects a backend other than the running one is opened
- **THEN** the dropdown is disabled with a restart tooltip and a restart is offered

#### Scenario: Runtime-only scene value is explicit

- **WHEN** the editor opens a scene configured for `webgpu`
- **THEN** the settings UI identifies it as runtime-only and does not offer to apply it to the editor

### Requirement: Packaged games SHALL expose the RHI choice among platform-supported backends

The game-side options UI (island game) SHALL offer the platform's supported backends and persist the choice to the scene's sibling config file through `Scene.SetConfig` and `Scene.SaveConfig`, without rewriting the scene document. The choice SHALL apply at next launch, and the UI SHALL keep a restart-required hint. The island game's private key=value settings file SHALL NOT hold an RHI value. The game script SHALL read its boot scene's config with `Scene.ReadConfig` and apply `r.rhi` through `Console.SetStartup` before `Engine.run`. Lua SHALL expose the active backend name and the supported list. Unrelated options SHALL retain their existing persistence behavior.

#### Scenario: Lua reports active backend

- **WHEN** a Lua script queries the active RHI
- **THEN** it returns the name of the backend actually in use (after any fallback), and the supported list matches the platform matrix

#### Scenario: Island RHI choice is saved beside the scene

- **WHEN** the user changes the island game's RHI option and leaves the options menu
- **THEN** the scene's sibling config file holds the new `r.rhi` value
- **AND** the scene document and the legacy key=value file are unchanged
- **AND** the active backend stays unchanged until restart

### Requirement: Headless CLI paths SHALL ignore RHI selection

The `furye-cli` headless subcommands (`cook`, `package`, `shaderc`) SHALL create no RHI device. The headless capture tools (`render-mesh`, `gui shot`) SHALL always use the OpenGL backend regardless of selection.

#### Scenario: Cook needs no GPU

- **WHEN** `furye-cli cook scene.bin --rhi vulkan,metal` runs on a machine with no display
- **THEN** shader cross-compilation runs through the compiler library and no window or GPU device is created
