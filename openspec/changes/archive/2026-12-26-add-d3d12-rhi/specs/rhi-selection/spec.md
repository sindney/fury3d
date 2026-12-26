# Spec Delta

## MODIFIED Requirements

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
