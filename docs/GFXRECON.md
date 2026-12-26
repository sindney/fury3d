# gfxrecon capture

Fury uses gfxrecon-gui v0.1.3 for replayable API captures, selected-draw inspection, and direct GUI opening. Capture is opt-in at process launch. Ordinary `fury` and `furye` launches do not spawn a controller, install a capture layer, or show the GPU button. The editor GPU Capture Profiler and its `--gpu-profiler` arguments have been removed; `--gpu-dump` remains available for low-level PNG/readback and render-graph diagnostics. Tracy remains the CPU/pass-timing profiler.

## Supported hosts and APIs

| Host | OpenGL | Vulkan | Metal |
| --- | --- | --- | --- |
| macOS arm64 | Capture and replay | Unsupported by gfxrecon-gui v0.1.3 | Outside this integration |
| Windows x64 | Capture and replay | Capture and replay | N/A |

Android capture and macOS Vulkan capture are not supported. Unsupported combinations fail with `unsupported_platform`; missing tools fail with `missing_tool`. The build downloads only the matching, hash-pinned archive and stages it under `examples/gfxrecon-gui/`. Set `FURY_WITH_GFXRECON=OFF` to omit acquisition and staging.

`tools/gfxrecon_session.py` does not wrap native D3D12 capture. On Windows x64, use the separate GFXReconstruct v1.0.4 D3D12 DLL-substitution and validation-replay commands in `docs/D3D12.md`, including its info-callback compatibility option.

Tool overrides are available as CMake options `FURY_GFXRECON_HOME`, `FURY_GFXRECON_CLI`, and `FURY_GFXRECON_GUI`, and as wrapper arguments/environment variables `--home`/`FURY_GFXRECON_HOME`, `--cli`/`FURY_GFXRECON_CLI`, and `--gui`/`FURY_GFXRECON_GUI`.

## Start an armed session

From the repository root:

```sh
# Runtime, macOS or Windows OpenGL
python3 tools/gfxrecon_session.py --api opengl -- examples/fury Player.lua Projects/city/city.bin --rhi=opengl

# Editor, OpenGL
python3 tools/gfxrecon_session.py --api opengl -- examples/furye Editor.lua Projects/city/city.bin --rhi=opengl

# Editor, native Windows Vulkan
python3 tools/gfxrecon_session.py --api vulkan -- examples/furye Editor.lua Projects/city/city.bin --rhi=vulkan
```

Use `--frames N` to select the bounded capture length (default 3) and `--session-root DIR` to choose the parent for fresh session directories. Arguments after the executable's `--` separator are forwarded literally; no shell command line is reconstructed. The wrapper validates `doctor desktop`, creates isolated tool settings, sets `FURY_GPU_CAPTURE_SESSION`, and tees controller JSONL to `<session>/events.jsonl`. It does not pass `--close-app`.

An OpenGL session retains startup/resource history for frame and selected-draw replay. That history is limited to 4 GiB and capture interception has runtime overhead, so arm only intentional capture launches. Each launch uses a new session; stop files are not reused.

## Enable capture from the editor

GPU Capture (gfxrecon) is an editor-only switch in Settings > Editor > Render > Debugging, stored in `imgui.ini` and never in a scene. While it is on, the GPU button appears immediately before Play. With the capture layer loaded, the button requests a capture. Without it, the button opens a prompt that saves the scene when it has unsaved changes, validates the tools with `tools/gfxrecon_session.py --check`, and relaunches the editor through the wrapper, so the session is armed from the first frame. A failed check keeps the editor open and shows the wrapper's reason, and a Metal backend cannot be captured.

The wrapper validates tools and host support on its own with `--check`, without starting a session:

```sh
python3 tools/gfxrecon_session.py --api opengl --check -- examples/furye
```

## Request and open captures

The grave-accent (`~`/backtick) console is available in both executables:

```text
gpucapture [request-id]
gpucapture.status
gpucapture.stop
gpucapture.open [path]
```

`gpucapture` publishes one atomic request and returns an error for duplicate or invalid IDs. Sequential captures can run in one process. Completion validates the capture file and frame range; OpenGL traces must also have their adjacent `<capture>.assets` directory, which has to stay with the trace when moving it. Vulkan `.gfxr` captures are self-contained. `gpucapture.stop` stops the controller without closing Fury. Without an armed session, commands print the required wrapper command and explain that capture cannot attach retroactively.

In `furye`, the GPU button appears immediately before Play while the GPU Capture switch is on or a compatible session is armed. Active requests disable the button to prevent duplicates. A completed capture opens in gfxrecon-gui automatically and leaves the result dialog with Open Folder, Open in gfxrecon-gui, and Close; failures preserve the request ID and controller diagnostics. Play continues to launch ordinary, uninstrumented `fury` unless it was separately started through the wrapper.

The GUI can also be launched directly:

```sh
# macOS
open -n examples/gfxrecon-gui/gfxrecon-gui.app --args --open /absolute/path/capture.trace

# Windows
examples\gfxrecon-gui\gfxrecon-gui.exe --open C:\absolute\path\capture.gfxr
```

Replay a frame or selected draw through the staged CLI:

```sh
# OpenGL trace; the JSON result carries the replayed PNG path
examples/gfxrecon-gui/gfxrecon-cli replay opengl --capture /path/capture.trace --frame 2
examples/gfxrecon-gui/gfxrecon-cli replay opengl --capture /path/capture.trace --execution 1

# Vulkan capture; keep each replay output in a fresh directory
examples/gfxrecon-gui/gfxrecon-cli replay frame --capture /path/capture.gfxr --frame 2 --out /tmp/fury-frame-replay
examples/gfxrecon-gui/gfxrecon-cli replay draw --capture /path/capture.gfxr --execution 1 --full --out /tmp/fury-draw-replay
```

See the bundle's `docs/CLI.md` for selected-execution replay and resource export arguments.

## Tests and migration

`tests/native/GpuCaptureClientTests.cpp` exercises the JSONL protocol with a fake controller. `tests/tools/test_gfxrecon_session.py` checks tool discovery, fresh sessions, isolated settings, literal argv, check mode, and error reporting without downloading or executing gfxrecon. Editor UI automation uses a fake session for Capture placement, duplicate prevention, completion/failure dialogs, and Play independence.

The packaged macOS smoke requires two captures each in `fury` and `furye`, app survival after stop, frame replay, selected-draw replay, and direct GUI opening. Native Windows OpenGL and Vulkan acceptance requires the same checks on that host; macOS results are not Windows evidence. Retain JSON and PNG artifacts with the session logs.

For old `--gpu-dump` viewer workflows, keep producing dumps with `./fury Editor.lua --gpu-dump /tmp/dump --gpu-dump-frame N` and inspect the PNGs and `rendergraph.json` directly. Use gfxrecon for capture/replay instead of `--gpu-profiler`.

Current automated/macOS results and the open native-Windows acceptance item are recorded in `verification/refactor-gpu-profiler-console.md`.
