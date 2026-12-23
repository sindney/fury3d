# rhi-selection delta

## MODIFIED Requirements

### Requirement: The RHI backend SHALL be selectable at startup through a defined resolution chain

Native backend selection SHALL resolve at engine startup through the config layers, first source winning: `--rhi=<backend>` CLI arg, `FURY_RHI` environment variable, the boot scene's config value for `r.rhi`, the Lua `Engine.run` `rhi` default override, `Config/DefaultEngine.json`, `Resource/Config/BaseEngine.json`, and platform default (`opengl`). Native names SHALL be `opengl`, `vulkan`, `metal`, and `webgpu`, subject to the runtime/editor/platform matrix. Native unknown or unsupported values SHALL warn and resolve to the native default. There SHALL be no runtime switching.

Browser builds SHALL support only `webgpu`, resolve it as the default before asynchronous device creation, and ignore lower-priority native config values with a diagnostic. Browser query APIs SHALL report `webgpu` after successful device creation and `none` while startup is pending or after failure. Browser startup SHALL NOT select or construct an OpenGL backend.

`r.rhi` SHALL remain a startup-read-only string CVar with platform-matrix validation and generated documentation. Runtime writes SHALL be rejected on every platform. The active backend after native fallback or browser failure SHALL remain available through the active-backend query.

#### Scenario: CLI arg wins on native

- **WHEN** a native engine launches with `--rhi=vulkan` while the boot scene's config says `opengl`
- **THEN** Vulkan is selected and the log names the chosen backend and CLI source

#### Scenario: Browser defaults to WebGPU

- **WHEN** the exported page starts with no RHI option
- **THEN** `webgpu` is selected before adapter/device request and no OpenGL device is constructed

#### Scenario: Browser rejects a different configured backend

- **WHEN** the pak scene config contains `r.rhi=opengl` or another non-WebGPU value
- **THEN** startup logs that the value is unsupported in the browser and keeps `webgpu`

#### Scenario: Boot scene config selects a native backend

- **WHEN** a native game script applies `r.rhi = "metal"` on a supported macOS build and no higher-priority source exists
- **THEN** Metal is selected before device creation and the CVar reports the scene source

#### Scenario: Scene config beats the native script default

- **GIVEN** native `Engine.run` passes `rhi = "opengl"` as a default override
- **WHEN** the boot scene's config has `r.rhi = "metal"` and it is applied before `Engine.run`
- **THEN** Metal is selected

#### Scenario: Runtime CVar write is rejected

- **GIVEN** startup has completed
- **WHEN** the user enters `r.rhi vulkan`
- **THEN** the command reports that `r.rhi` is startup-read-only and the active backend does not change

#### Scenario: Unknown native value falls to default

- **WHEN** a native engine launches with `--rhi=dx12`
- **THEN** a warning names the unsupported value and OpenGL is selected

### Requirement: Each platform SHALL expose a defined backend support matrix

The supported/selectable native runtime backends SHALL be: Windows `opengl, vulkan, webgpu`; macOS `opengl, vulkan, metal, webgpu`; Linux `opengl, vulkan`. Native editor backends SHALL remain Windows `opengl, vulkan` and macOS `opengl, vulkan, metal`. Browser runtime SHALL expose exactly `webgpu` and SHALL have no editor matrix. Game UIs SHALL list only the current executable/platform's compiled-in backends. A backend compiled out via CMake SHALL be treated as unsupported.

#### Scenario: Browser supported list contains one entry

- **WHEN** browser Lua queries supported RHI backends
- **THEN** it receives exactly `webgpu`

#### Scenario: macOS editor remains unchanged

- **WHEN** the native macOS editor settings RHI dropdown opens
- **THEN** it offers exactly `opengl`, `vulkan`, and `metal`

#### Scenario: Windows native runtime includes WebGPU

- **WHEN** the native Windows runtime query runs with WebGPU compiled in
- **THEN** it offers exactly `opengl`, `vulkan`, and `webgpu`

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
