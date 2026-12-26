# rhi-selection

## Purpose

Startup selection of the active RHI backend: the resolution chain across CLI arg, environment, Lua option, shared JSON CVar setting, editor ini, and platform default; the per-platform backend support matrix; OpenGL fallback on backend failure; editor and packaged-game UI exposure; and headless CLI paths that ignore selection.
## Requirements
### Requirement: The RHI backend SHALL be selectable at startup through a defined resolution chain

Native backend selection SHALL resolve at engine startup through the config layers, first source winning: `--rhi=<backend>` CLI arg, `FURY_RHI` environment variable, the boot scene's config value for `r.rhi`, the Lua `Engine.run` `rhi` default override, `Config/DefaultEngine.json`, `Resource/Config/BaseEngine.json`, and platform default (`opengl`). Native names SHALL be `opengl`, `vulkan`, `metal`, `webgpu`, and `d3d12`, subject to the runtime/editor/platform matrix. Native unknown or unsupported values SHALL warn and resolve to the native default. There SHALL be no runtime switching; changing the backend takes effect on next launch. There SHALL be no editor ini or global settings source.

Browser builds SHALL support only `webgpu`, resolve it as the default before asynchronous device creation, and ignore lower-priority native config values with a diagnostic. Browser query APIs SHALL report `webgpu` after successful device creation and `none` while startup is pending or after failure. Browser startup SHALL NOT select or construct an OpenGL backend.

`r.rhi` SHALL remain a startup-read-only string CVar with platform-matrix validation and generated documentation. The layers SHALL feed the same CVar before device creation on native; the boot scene's config is applied by the game script through `Console.SetStartup` before `Engine.run`, or by the editor launcher for a scene argument. Runtime writes SHALL be rejected on every platform. The active backend after native fallback or browser failure SHALL remain available through the active-backend query.

#### Scenario: CLI arg wins on native

- **WHEN** a native engine launches with `--rhi=vulkan` while the boot scene's config says `opengl`
- **THEN** Vulkan is selected and the log names the chosen backend and CLI source

#### Scenario: Native runtime selects WebGPU

- **WHEN** `fury` launches with `--rhi=webgpu` on a supported host with the backend compiled in
- **THEN** WebGPU is selected before device creation and the active-backend query reports `webgpu`

#### Scenario: Native Windows selects D3D12

- **WHEN** `fury` or `furye` launches with `--rhi=d3d12` on Windows with the backend compiled in
- **THEN** D3D12 is selected before device creation and the active-backend query reports `d3d12`

#### Scenario: Browser defaults to WebGPU

- **WHEN** the exported page starts with no RHI option
- **THEN** `webgpu` is selected before adapter/device request and no OpenGL device is constructed

#### Scenario: Browser rejects a different configured backend

- **WHEN** the pak scene config contains `r.rhi=opengl` or another non-WebGPU value
- **THEN** startup logs that the value is unsupported in the browser and keeps `webgpu`

#### Scenario: Boot scene config selects a native backend

- **WHEN** a native game script applies `r.rhi = "metal"` on a supported macOS build and no higher-priority source exists
- **THEN** Metal is selected before device creation and the CVar reports the scene source

#### Scenario: Project default selects the backend

- **WHEN** `Config/DefaultEngine.json` contains `r.rhi` = `"vulkan"` on a supported build and no higher-priority source is present
- **THEN** Vulkan is selected before device creation

#### Scenario: Scene config beats the native script default

- **GIVEN** native `Engine.run` passes `rhi = "opengl"` as a default override
- **WHEN** the boot scene's config has `r.rhi = "metal"` and it is applied before `Engine.run`
- **THEN** Metal is selected

#### Scenario: Runtime CVar write is rejected

- **GIVEN** startup has completed
- **WHEN** the user enters `r.rhi vulkan`
- **THEN** the command reports that `r.rhi` is startup-read-only and the active backend does not change

#### Scenario: Default is OpenGL

- **WHEN** a native engine launches with no rhi specified anywhere
- **THEN** the OpenGL backend is selected

#### Scenario: Unknown native value falls to default

- **WHEN** a native engine launches with `--rhi=dx12`
- **THEN** a warning names the unsupported value and OpenGL is selected

### Requirement: Each platform SHALL expose a defined backend support matrix

The supported/selectable native runtime backends SHALL be: Windows `opengl, vulkan, d3d12, webgpu`; macOS `opengl, vulkan, metal, webgpu`; Linux `opengl, vulkan`. Native editor backends SHALL be Windows `opengl, vulkan, d3d12` and macOS `opengl, vulkan, metal` (WebGPU remains runtime-only for native). Browser runtime SHALL expose exactly `webgpu` and SHALL have no editor matrix. Game UIs SHALL list only the current executable/platform's compiled-in backends. A backend compiled out via CMake (`FURY_RHI_VULKAN=OFF`, `FURY_RHI_METAL=OFF`, `FURY_RHI_WEBGPU=OFF`, `FURY_RHI_D3D12=OFF`) SHALL be treated as unsupported.

#### Scenario: Browser supported list contains one entry

- **WHEN** browser Lua queries supported RHI backends
- **THEN** it receives exactly `webgpu`

#### Scenario: macOS editor remains unchanged

- **WHEN** the native macOS editor settings RHI dropdown opens
- **THEN** it offers exactly `opengl`, `vulkan`, and `metal`

#### Scenario: Windows native runtime includes WebGPU

- **WHEN** the native Windows runtime query runs with WebGPU compiled in and D3D12 compiled out
- **THEN** it offers exactly `opengl`, `vulkan`, and `webgpu`

#### Scenario: Windows native runtime includes D3D12 and WebGPU

- **WHEN** the native Windows runtime query runs with all supported backends compiled in
- **THEN** it offers exactly `opengl`, `vulkan`, `d3d12`, and `webgpu`

#### Scenario: Windows native editor includes D3D12

- **WHEN** the native Windows editor settings RHI dropdown opens with D3D12 compiled in
- **THEN** it offers exactly `opengl`, `vulkan`, and `d3d12`

#### Scenario: Editor rejects runtime-only WebGPU

- **WHEN** `furye` receives `--rhi=webgpu`
- **THEN** it logs that WebGPU is unsupported for the editor and resolves to the platform default

### Requirement: A failed backend SHALL fall back to OpenGL with a logged error

After native device and swapchain creation, the selected backend SHALL run a basic probe (create a texture, create a trivial pipeline, clear and present one frame). Any native failure in device creation, surface creation, or the probe SHALL log the error and re-initialize with the OpenGL backend. Native fallback SHALL NOT occur silently.

Browser adapter/device/surface/probe failure SHALL log the failing step and display the HTML error overlay. It SHALL NOT attempt OpenGL fallback because the browser build contains no OpenGL backend. The failed state SHALL leave the main browser thread responsive and SHALL NOT enter the game loop.

#### Scenario: Native Vulkan init failure falls back

- **WHEN** `--rhi=vulkan` is requested on a machine whose Vulkan driver fails device creation
- **THEN** the error is logged with the failing step, and the native engine continues with OpenGL in the same launch

#### Scenario: Native probe failure falls back

- **WHEN** the native probe frame cannot be presented on the selected backend
- **THEN** the failure is logged and the engine falls back to OpenGL

#### Scenario: Browser device failure has no OpenGL fallback

- **WHEN** browser adapter/device creation or the WebGPU probe fails
- **THEN** the page displays the failure and no game loop or OpenGL initialization starts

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
