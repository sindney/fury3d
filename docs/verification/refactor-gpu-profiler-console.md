# GPU profiler console verification

Verification date: 2026-12-14. Host: macOS arm64, OpenGL, normal `build/` and isolated `build-asan/` (runtime output `/tmp/fury-asan-bin`).

## Automated results

- `console_manager_tests`: pass, normal and ASAN. Covers RAII lifetime, duplicate rejection, strict parsing, source priorities, accessors, commands, and deterministic listing.
- `gpu_capture_client_tests`: pass, normal and ASAN. Covers incremental JSONL, atomic requests, repeated capture, completion matching, artifact validation, and stop.
- `tests/tools/test_gfxrecon_session.py`: 3/3 pass. Covers fresh session paths, isolated settings, literal argv, unsupported APIs, and missing tools.
- `fury --console-doc A && fury --console-doc B && cmp A B`: pass, no window and byte-identical output.
- Full headless manifest: 42 pass, 1 expected skip (`ui_saved_scene_verify`, missing editor-ui precondition in that headless-only run).
- Full editor UI suite: 15/15 pass. Includes conditional Capture placement, duplicate prevention, dialogs, Profiler tables/clipboard/virtualization, shadow selection persistence, and GI override assertions.
- Render-thread editor smoke (`select_and_edit_known_node --render-thread=1`): pass.
- `console_live_render.lua`: pass with `--render-thread=0` and `--render-thread=1`; includes CSM count changes and streaming disable/re-enable/flush.
- Baked probe render smoke: pass; GI overrides do not mutate components or baked settings.
- Streaming instanced lifecycle including live disable/re-enable, resize, flush, stale-work invalidation, scene replacement, and shutdown: pass.
- Metal and Vulkan `tests/cluster_lod_render.py`: pass; `GpuDump` diagnostics remain active after legacy viewer removal.
- ASAN full editor UI suite: pass. ASAN native console/capture tests, streaming lifecycle, and both live render-thread modes: pass, with no sanitizer findings.
- `git diff --check`: clean. Generated/capture output is under ignored `test-artifacts/`; build outputs and pinned payload directories are ignored. No capture JSONL, traces, PNGs, or build products are untracked in the implementation diff.

## Real gfxrecon-gui v0.1.3 evidence

The user explicitly authorized execution of the pinned `sindney/gfxrecon-gui` v0.1.3 binaries. `doctor desktop` reported OpenGL available and Vulkan `unsupported_platform` on macOS.

For both `fury` and `furye`:

- Two distinct three-frame captures completed in one process.
- The application continued presenting for ten frames after `gpucapture.stop`, then closed itself.
- `replay opengl --frame 2` returned `ok: true` and a rendered PNG.
- `replay opengl --execution 1` returned `ok: true`, a draw/frame identity, a rendered PNG, pipeline state, and 11 resources.
- Direct `gfxrecon-gui --open <capture.trace>` loaded and indexed the trace and produced an OpenGL preview; shutdown was clean after the test terminated the GUI.

Retained local evidence: `test-artifacts/refactor-gpu-profiler-console/macos/{fury,furye}/` contains `result.json`, `events.jsonl`, frame/draw replay logs and PNGs, and GUI-open logs. This directory is intentionally ignored and is not part of the commit payload.

## Native Windows acceptance

Verification date: 2026-12-15. Host: Windows 11 Home x64, AMD Radeon 8060S Graphics (driver 32.0.32029.2010), `build-engine/` Debug with Visual Studio 18 2026. The pinned gfxrecon-gui v0.1.3 windows-x64 bundle is staged at `examples/gfxrecon-gui/`; `doctor desktop` reported OpenGL (apitrace) and Vulkan (gfxreconstruct) available.

Automated results:

- `console_manager` and `gpu_capture_client`: pass.
- `tests/tools/test_gfxrecon_session.py`: 3/3 pass. The fake controller is now a `csc`-compiled `gfxrecon-cli.exe` on Windows, where a shebang script cannot be executed as the tool.
- `fury --console-doc A && fury --console-doc B && cmp A B`: pass, no window and byte-identical output.
- Console headless lanes (`console_smoke`, `console_render_smoke`, `console_streaming_smoke`): 3/3 pass with `--fury examples/fury.exe`. The runner's default `examples/fury` does not exist on Windows, so the argument is required there.

For both `fury` and `furye`, on both OpenGL and Vulkan:

- Two distinct three-frame captures completed in one process.
- The application continued presenting for ten frames after `gpucapture.stop`, then closed itself.
- `replay opengl --frame 2` and `replay frame --frame 2` returned `ok: true` and a rendered PNG.
- `replay opengl --execution 1` returned `ok: true`, a draw/frame identity, a rendered PNG, pipeline state, and 6 resources. `replay draw --execution 1 --full` returned the `vkCmdDrawIndexed` execution, its frame, images, and buffer readbacks.
- Direct `gfxrecon-gui --open` loaded and indexed a `.trace` (4402 calls, OpenGL preview) and a `.gfxr` (5896 calls, frame 1 rendered).

The first Vulkan session failed completion validation: `capture_complete` names a self-contained `.gfxr`, and the client required an adjacent `<capture>.assets` directory that only apitrace traces produce. `GpuCaptureClient` now requires companion assets for OpenGL only.

Retained local evidence: `test-artifacts/refactor-gpu-profiler-console/windows/{fury,furye}/{opengl,vulkan}/` contains `wrapper.log`, `events.jsonl`, `fury-result.json`, frame/draw replay logs and PNGs; `windows/gui/` contains the GUI-open logs. This directory is intentionally ignored.

### Grave-accent overlay, interactive check

`fury Player.lua Projects/feature/feature.bin --rhi=opengl` was driven with synthetic keyboard input on the real window, with a window screenshot after each step (`windows/overlay/`):

- Grave opens the bottom overlay with the input focused and no grave character in it.
- Typing `gpucap` lists the fuzzy matches `gpucapture`, `gpucapture.open`, `gpucapture.stop`, `gpucapture.status`; Tab completes to `gpucapture `.
- Enter runs `gpucapture`, which prints the relaunch guidance for an unarmed session, and clears the input.
- Up recalls the previous command (`gpucapture.status`).
- Escape closes the overlay and is not routed to the game, which closes on Escape.
- After Escape, W reaches the game again: the view changes exactly as in a control run that never opened the overlay. In both runs the view goes black, which is this scene's own camera behaviour and not an overlay effect.
- Grave reopens the overlay; Escape closes it again.

## Open host validation and user acceptance

- Task 6.6 was deferred on 2026-12-14 and ran on native Windows on 2026-12-15; the archived task is amended. macOS evidence remains macOS evidence.
- Profiler and Capture workflows were verified through injected UI automation and real capture logs. The macOS interactive overlay check was not repeated.
