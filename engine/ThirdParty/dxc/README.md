# DirectX Shader Compiler (DXC)

Pinned Windows DXC distribution used for host/development DXIL compilation and
validation/signing (`-DFURY_WITH_DXC=ON`). `FURY_RHI_WEBGPU=ON` fetches it too:
the Dawn SDK loads `dxcompiler.dll` at runtime (see `../Dawn.md`).

- Version: `v1.10.2611` (November 2026 DX Compiler release)
- Source: https://github.com/microsoft/DirectXShaderCompiler/releases/tag/v1.10.2611
  - Asset: `dxc_2026_11_26.zip`
  - SHA256: `c3a3a2ae487b80907671eb2b141749a875fe316f50de228d1bf20eb96374f113`
- Licenses: MIT, LLVM, and Microsoft licenses in the archive root
  (`LICENCE-MIT.txt`, `LICENSE-LLVM.txt`, `LICENSE-MS.txt`).

## Fetching and staging

The payload is not in git. When `FURY_WITH_DXC=ON` or `FURY_RHI_WEBGPU=ON` on
Windows, configure runs `tools/cmake/FetchPinnedArchive.cmake` with the pinned
URL and SHA256 into `ThirdParty/dxc/windows-x86_64/`. A `.pinned-version` marker
file records the version; a matching marker skips download, and a missing or
different marker replaces the payload.

CMake stages `dxcompiler.dll` and `dxil.dll` beside host/development executables
in `FURY_RUNTIME_OUTPUT_DIR` through `fury_stage_tools`. `dxcompiler.dll` runs
compilation and internal validation only; validation and DXIL signing (container
header retail hash) must run through the external validator from `dxil.dll`
(`IDxcValidator::Validate` with `DxcValidatorFlags_InPlaceEdit`, loaded from the
executable directory). Packaged games do not receive DXC through this path; a
packaged WebGPU game needs `dxcompiler.dll` and `dxil.dll` next to its
executable.

`-DFURY_WITH_DXC=OFF` (the default during bring-up) performs no fetch, stages no
DXC DLLs, and does not register `dxc_host_probe`, unless `FURY_RHI_WEBGPU=ON`
pulls the payload in for Dawn.

## Layout

The archive is unpacked at the platform directory root:

```
windows-x86_64/
  .pinned-version
  inc/                  public DXC headers (dxcapi.h, dxcisense.h, ...)
  lib/x64/              x64 import libraries (dxcompiler.lib, dxil.lib)
  lib/x86/              x86 import libraries (unused on x64)
  lib/arm64/            arm64 import libraries (unused on x64)
  bin/x64/              dxcompiler.dll, dxil.dll, dxc.exe, dxv.exe
  bin/x86/, bin/arm64/  non-x64 binaries from the upstream archive
  LICENCE-MIT.txt, LICENSE-LLVM.txt, LICENSE-MS.txt
```

`dxcompiler.lib` supplies `DxcCreateInstance` from `dxcompiler.dll`. `dxil.dll`
also exports `DxcCreateInstance`; load it by full path from the executable
directory and call its own `DxcCreateInstance` export so `CLSID_DxcValidator`
resolves to the external signing validator rather than dxcompiler's internal
non-signing one.

## Updating

1. Pick a stable release tag from
   https://github.com/microsoft/DirectXShaderCompiler/releases.
2. Record the asset filename, version tag, and SHA256 (published in the release
   API asset `digest`) in `engine/CMakeLists.txt` and above.
3. Delete `ThirdParty/dxc/windows-x86_64/` (or its `.pinned-version` marker) and
   reconfigure with `-DFURY_WITH_DXC=ON` to refetch and reverify.
4. Run `dxc_host_probe` and CTest (`dxc_host_probe`) to confirm compilation,
   validation, signing, and invalid-HLSL diagnostics.
