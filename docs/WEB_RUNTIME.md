# Web runtime export

The web player is a runtime-only Emscripten build of the basic deferred renderer. It uses SDL2 canvas/input and WebGPU, with no OpenGL/WebGL context, browser threads, SharedArrayBuffer, COOP, or COEP.

## Toolchain pins

- Emscripten SDK `7.0.5` (`8a4769663e53a3b44b1da03809cb079b45e032a4`).
- `emdawnwebgpu` port `v20261105.214757` (Dawn `dfc836b2`), selected with `--use-port=emdawnwebgpu`.
- Browser automation: Playwright `1.66.1`, Chromium `161.0.8219.4`.

Activate an emsdk 7.0.5 installation before running the commands below. Emscripten 7.x requires Python 3.10 or newer.

## Cook and package on the host

Build the native `furye-cli` with WGSL cooking support (run from the repository root):

```sh
cmake -S engine -B build-web-host -DCMAKE_BUILD_TYPE=Release \
  -DFURY_WITH_TINT=ON \
  -DFURY_RUNTIME_OUTPUT_DIR="$(pwd)/build-web-host/bin"
cmake --build build-web-host --target furye-cli
```

Then package the scene for WebGPU with portable textures (run this section from `examples/`):

```sh
../build-web-host/bin/furye-cli package Projects/city/city.bin \
  --rhi webgpu --texture-target web \
  --ddc /absolute/path/to/web-ddc \
  --manifest /absolute/path/to/game.cookmanifest.json \
  --output /absolute/path/to/game.pak
```

The `web` target emits mip-complete, unsupercompressed KTX2: RGBA8/sRGB for color and normal textures and RGBA16F for HDR. The baseline does not require `texture-compression-bc`. Existing `legacy` and `modern` BC packages are host profiles, not portable browser defaults.

The pak contains the boot scene, nested Lua, meshes, UI resources, cooked WGSL, and reflection data. `game.cookmanifest.json` maps shader paths and permutations to cooked WGSL hashes, so GLSL sources and host compilers are not packaged or needed at runtime. The city showcase boots `FeatureGame.lua` with its RmlUi overlay; other paks use `Player.lua`. Serve only the generated deployment; source assets and host DDC are not runtime inputs.

## Build the static deployment

```sh
emcmake cmake -S engine -B build-web -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DFURY_WEB_PAK=/absolute/path/to/game.pak
cmake --build build-web --target fury
```

Outputs are written to `build-web/web/`:

- `fury.html`
- `fury.js`
- `fury.wasm`
- `fury.data` when a pak is preloaded

The pak is mapped to `/game/game.pak` in MEMFS. The runtime selects `/game` as its virtual working directory, mounts the existing `PakBackend`, and boots `FeatureGame.lua` for the city showcase or `Player.lua` for other scenes with the pak's boot scene. MEMFS writes, including logs and settings, are ephemeral and are not persistent saves.

`FURY_WEB_TEXTURE_BC=ON` declares a BC package instead and makes startup validate `texture-compression-bc`. Leave it off for the uncompressed profile. `FURY_WEB_SAFE_HEAP=ON` enables safe-heap and assertion diagnostics. The runtime links with a 2 MB Wasm stack because single-threaded Jolt jobs execute inline and exceed Emscripten's 64 KB default. Explicitly enabling Tracy, Kraut, gfxrecon, Slang, Tint, Vulkan, or shared libraries fails configure because those are host-only or unsupported in this target.

## Serve locally

```sh
python3 tools/web/serve.py build-web/web --port 8080
```

Open `http://127.0.0.1:8080/fury.html` in a WebGPU-capable browser. The server supplies JavaScript, Wasm, and data MIME types and adds no cross-origin isolation headers. Any ordinary static host is sufficient. HTTP gzip or Brotli can reduce download size without changing pak integrity checks.

While boot runs, the HTML shell shows the Fury3D logo on a pure black background (`#000000`) with loading phase text along the bottom; the page favicon uses the cat mark. The splash overlay covers the WebGPU probe until the first `Engine::StepFrame` game frame has rendered, and is then dismissed cleanly. Loading, pak, Lua, adapter/device, shader, and fatal runtime errors appear in the page overlay (hiding the splash if still up) and browser console. A loading screen alone is not evidence of successful rendering.

## Browser smoke

```sh
npm ci --prefix tools/web
node tools/web/node_modules/playwright/cli.js install chromium webkit
node tools/web/run.mjs build-web/web test-artifacts/web-runtime
```

The runner appends `deterministic=1` to pin scene time, animation poses, smoke state, and the FPS badge, and captures after 40 rendered frames. It records the software-WebGPU Chromium flags in `tools/web/run.mjs`, captures browser logs and actual/expected/diff images, rejects compiler/source asset requests, and checks that no COOP/COEP headers are present. Set `FURY_BROWSER=webkit` to run the same suite in Playwright WebKit. `FURY_HDR=0` and `FURY_HDR=1` select independent captures and compare them with `tests/baselines/webgpu-browser/hdr-0.png` and `hdr-1.png` (mean absolute difference at most 1.0 and at most 0.5% channel deltas above 8). Chromium has its own baselines under `tests/baselines/webgpu-chromium/`; software-renderer differences are not forced to match WebKit. The suite also checks async buffer readback, Jolt and inline-loader semantics, physical RmlUi input, pointer lock, focus reset, resize, reload, and clean shutdown. `FURY_DEVICE_LOSS_TEST=1` selects the expected device-loss path, and `FURY_EXPECT_FATAL='<substring>'` checks a negative deployment's overlay. Native Dawn runs are not browser evidence. Browser image baselines are independent of native WebGPU baselines.

## Feature scope

Supported baseline: whole-mesh basic deferred rendering with HDR off/on, Lua gameplay, single-threaded Jolt, inline/cooperative asset loading, RmlUi, SDL keyboard/mouse/text/wheel/focus, canvas resize and device-pixel-ratio changes.

Disabled in this profile: editor and host CLI tools, import/cook/probe baking, native dialogs, Tracy, gfxrecon relaunching, Slang/Tint compilation, compute/SSBO clustered lighting, GPU cluster/indirect rendering, visibility buffers, persistent saves, HTTP on-demand pak streaming, pthreads, and Asyncify. Requests for unsupported advanced render paths retain ordinary whole-mesh deferred geometry and emit diagnostics.

Mobile browsers and Windows WebKit are not certified. Windows Chromium uses SwiftShader for browser coverage; Windows WebKit does not expose WebGPU in the current validation environment. Real-GPU interactive review and deployment/frame-time measurements are recorded separately in the OpenSpec verification evidence.
