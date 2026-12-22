# rhi-selection delta

## MODIFIED Requirements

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

- **WHEN** a native engine launches with no rhi specified anywhere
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
