# Dawn and Tint

The `dawn` submodule is pinned to `3c897ef8683353da7a16b53ccf2a5a46a2e3b920` (2026-12-20). Dawn and its matching Tint sources come from <https://dawn.googlesource.com/dawn>.

Initialize it with:

```sh
git submodule update --init engine/ThirdParty/dawn
```

`FURY_RHI_WEBGPU=ON` builds the monolithic shared `webgpu_dawn` runtime with Metal on macOS and D3D12 on Windows. `FURY_WITH_TINT=ON` builds host Tint libraries independently for shader cooking. Enabling either option uses Dawn's `DAWN_FETCH_DEPENDENCIES` flow to fetch the dependency revisions in its `DEPS` file; depot_tools is not required.

The Fury build disables Dawn samples, tests, benchmarks, protobuf, GLFW, OpenGL, Vulkan, SwiftShader, null backends, and unused Tint readers/writers. Tint's SPIR-V reader and WGSL reader/writer are enabled. `webgpu_dawn` is staged beside the Fury executables; Windows also stages the SDK's redistributable `d3dcompiler_47.dll`. Dawn types stay under `engine/Fury/RHI/WebGPU/`; `WgpuCompat` isolates the C API.

The Dawn revision and WGSL binding schema are shader-cache inputs. Changing either requires recooking WGSL artifacts.
