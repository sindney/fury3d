# Dawn and Tint

Dawn and its matching Tint come from the pinned prebuilt SDK release `v20261225.195847` (Dawn `2dbf4a96a139011949c7c57d096c4302482131f5`) at <https://github.com/google/dawn/releases/tag/v20261225.195847>. There is no Dawn submodule: `FURY_RHI_WEBGPU=ON` or `FURY_WITH_TINT=ON` fetches the platform archive into `dawn-sdk/<platform>/` with `tools/cmake/FetchPinnedArchive.cmake`, the same flow Slang and DXC use. The payload is not in git.

The SDK is a Release /MD build, so either option needs `-DCMAKE_BUILD_TYPE=Release` (RelWithDebInfo and MinSizeRel also link). Debug links would mismatch on `_ITERATOR_DEBUG_LEVEL`.

`FURY_RHI_WEBGPU=ON` links the SDK's static `webgpu_dawn` runtime with D3D12 on Windows and Metal on macOS. `FURY_WITH_TINT=ON` links the SDK's Tint static libraries for shader cooking in `furye-cli`; packaged runtimes do not invoke Tint. Dawn types stay under `engine/Fury/RHI/WebGPU/`; `WgpuCompat` isolates the C API.

The SDK's Tint headers include `src/utils/compiler.h`, which the archive does not ship; `dawn-shim/src/utils/compiler.h` provides the three macros they use. Recheck it when bumping the SDK.

On Windows the SDK's Dawn loads `dxcompiler.dll` at runtime; without it device creation fails. `FURY_RHI_WEBGPU=ON` therefore fetches the pinned DXC payload (see `dxc/README.md`) and stages `dxcompiler.dll` and `dxil.dll` beside the Fury executables, together with `d3dcompiler_47.dll`, which Dawn also opens at startup. A packaged WebGPU game needs the same DLLs next to its executable.

The Dawn revision and WGSL binding schema are shader-cache inputs. Changing either requires recooking WGSL artifacts.
