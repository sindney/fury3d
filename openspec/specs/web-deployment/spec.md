# web-deployment

## Purpose

Web export packaging and static deployment: host cook/package of a self-contained WebGPU pak with portable texture and WGSL profiles, pak-aware Lua loading, Emscripten static output, preloaded pak mounting, static serving, browser capture baselines, and reproducible export documentation.

## Requirements

### Requirement: Host tools SHALL produce a self-contained web pak

The existing native `furye-cli` SHALL cook the selected scene for `webgpu` and package its scene, scripts, meshes, UI, textures, WGSL, and reflection artifacts into one pak. The web profile SHALL include only the supported basic deferred shader set and SHALL record enough metadata to reproduce the selected texture and shader profiles.

#### Scenario: Web pak needs no loose source assets

- **WHEN** the web pak is tested with source assets and host DDC unavailable
- **THEN** its boot scene loads and renders without invoking a compiler or accessing host paths

### Requirement: The baseline web texture profile SHALL NOT require optional compression features

The `web` texture target SHALL emit mip-complete KTX2 textures with universally uploadable uncompressed color/normal payloads and supported floating-point HDR payloads. Existing legacy/modern BCn packages MAY be used only when the deployment declares and runtime validates the corresponding WebGPU feature. Unsupported compressed data SHALL fail with the texture path and required feature.

#### Scenario: Baseline package works without BC support

- **WHEN** the web-profile pak starts on a device without `texture-compression-bc`
- **THEN** baseline textures upload and render without requesting that feature

#### Scenario: Uncompressed KTX2 levels upload correctly

- **WHEN** the runtime reads an uncompressed web-profile KTX2 with multiple mip levels
- **THEN** the KTX loader accepts its vkFormat and uploads each level with correct dimensions, row/block layout, and mip order

### Requirement: Pak-resident Lua entry points SHALL not bypass the asset backend

The web launcher and included sample scripts SHALL load every required Lua chunk through `FileUtil`/the asset backend plus Lua `load`, or install an equivalent pak-aware package loader. Raw `dofile`/`loadfile` access to a path that exists only in the pak SHALL NOT be required. Any Lua standard-library file access SHALL target intentional MEMFS files only.

#### Scenario: Island-style nested script loads from pak

- **WHEN** a boot script loads another script that is present only as a pak entry
- **THEN** the nested chunk resolves through the asset backend and no host filesystem or loose URL is needed

### Requirement: Emscripten SHALL produce a static web deployment

The web build SHALL emit an HTML entry point, JavaScript loader, Wasm binary, and preloaded data containing the pak into a reproducible output directory. It SHALL use `emdawnwebgpu` and Emscripten's SDL2 port, with editor, host CLI, import tools, native dialogs, Tracy, and native capture/relaunch dependencies disabled. Configuration SHALL fail clearly for an explicitly enabled unsupported native-only feature.

#### Scenario: Clean Emscripten configure and build

- **WHEN** a developer configures with the documented Emscripten SDK and web pak path
- **THEN** the build produces all static deployment files and no host executable or native tool dependency is required to serve them

### Requirement: Browser boot SHALL mount the preloaded pak through the existing asset backend

Emscripten preloaded data SHALL place the pak at a defined virtual path. Startup SHALL mount it through `PakBackend`, read its boot entry, and preserve canonical asset paths, ranged reads, decompression, and integrity checks. Browser boot SHALL NOT require loose asset URLs or a second HTTP asset protocol.

#### Scenario: Pak corruption is still detected

- **WHEN** a preloaded pak entry or index fails its integrity check
- **THEN** boot or asset loading fails with the same canonical-path diagnostic as native pak loading

### Requirement: The deployment SHALL be servable as ordinary static content

The documented local server and deployment guide SHALL serve JavaScript, Wasm, and data with correct content types and byte-range behavior where needed. The baseline SHALL NOT require COOP/COEP, SharedArrayBuffer, WebSockets, or a custom backend service. HTTP gzip or Brotli MAY be used for download size without changing pak integrity semantics.

#### Scenario: Static server smoke

- **WHEN** the output directory is served by the documented static server without isolation headers
- **THEN** the browser loads all deployment files and reaches the rendered scene

### Requirement: Browser captures SHALL have independent baselines and diagnostics

Browser automation SHALL store WebGPU-browser baselines separately from native WebGPU and other RHI baselines. Failures SHALL retain browser console logs, actual screenshots, and comparison metrics. Tests SHALL use deterministic simulation/camera state and SHALL NOT require byte-identical PNGs.

#### Scenario: Browser regression produces reviewable artifacts

- **WHEN** an HDR-on browser capture exceeds its tolerance
- **THEN** the runner retains actual/expected/diff evidence and browser logs identifying the failing scenario

### Requirement: Web export documentation SHALL reproduce the complete flow

The change SHALL document host cook/package commands, Emscripten SDK setup, CMake/link options, output layout, local serving, browser requirements, supported basic-renderer feature set, disabled advanced paths, and known storage/performance limitations.

#### Scenario: Fresh checkout follows the guide

- **WHEN** a developer follows only the documented web export flow with the required SDK and submodules
- **THEN** they produce and serve the basic sample without undocumented manual file copies
