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

## Open host validation and user acceptance

- Task 6.6 is deferred by user decision on 2026-12-14: native Windows OpenGL and Vulkan acceptance was not run because this session has no Windows host. Repeat the same two-capture, stop-survival, frame replay, selected-draw replay, and direct-open checks on native Windows and retain host-specific JSON/PNG evidence, then amend the archived task. macOS evidence is not Windows evidence.
- The grave-accent overlay was build-tested and its dispatcher was exercised headlessly, but a brief interactive visual check of focus, history/completion, and keyboard restoration is still recommended. Profiler and Capture workflows were verified through injected UI automation and real capture logs.
