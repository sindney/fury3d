## REMOVED Requirements

### Requirement: The editor SHALL visualize GPU frame captures

**Reason**: gfxrecon-gui v0.1.3 replaces the read-only built-in GPU Capture Profiler with replayable API captures, draw inspection, and direct GUI opening.

**Migration**: Use `tools/gfxrecon_session.py` to launch an instrumented `fury`/`furye`, request a trace with `gpucapture` or the Capture button, and open the result in gfxrecon-gui. The `--gpu-profiler` editor arguments and GPU Capture Profiler window are removed. Continue using `--gpu-dump` for PNG/render-graph diagnostics and cluster diagnostic logs; RHI readbacks and Tracy are unchanged.
