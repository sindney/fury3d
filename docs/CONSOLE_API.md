# Console API

Generated from the native console registry. Do not edit manually.

Use `name` to get a variable, `name value` to set it, and `name ?` or `help name` for help. `console.list [filter] [group]` lists entries.

| Name | Kind | Group | Type | Default | Arguments | Flags | Help |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `gpucapture` | command | capture | none |  | `[request-id]` | runtime | Request a bounded capture in an armed gfxrecon session |
| `gpucapture.open` | command | capture | none |  | `[path]` | runtime | Open a completed capture in gfxrecon-gui |
| `gpucapture.status` | command | capture | none |  | `` | runtime | Show capture session state, artifact, and errors |
| `gpucapture.stop` | command | capture | none |  | `` | runtime | Stop the capture controller without closing Fury |
| `console.list` | command | console | none |  | `[filter] [group]` | runtime | List console variables and commands |
| `help` | command | console | none |  | `<name>` | runtime | Show console variable or command help |
| `r.debug.buoyancy` | variable | debug | bool | 0 | `` | runtime | Draw buoyancy float points |
| `r.debug.csmcolors` | variable | debug | bool | 0 | `` | runtime | Color CSM cascades |
| `r.debug.custombounds` | variable | debug | bool | 0 | `` | runtime | Draw custom bounds |
| `r.debug.grid` | variable | debug | bool | 1 | `` | runtime | Show the editor reference grid |
| `r.debug.joints` | variable | debug | bool | 0 | `` | runtime | Draw joint skeletons of skinned meshes in the editor viewport |
| `r.debug.lightbounds` | variable | debug | bool | 0 | `` | runtime | Draw light bounds |
| `r.debug.lodcolors` | variable | debug | bool | 0 | `` | runtime | Tint meshes by LOD |
| `r.debug.meshbounds` | variable | debug | bool | 0 | `` | runtime | Draw mesh bounds |
| `r.debug.octreebounds` | variable | debug | bool | 0 | `` | runtime | Draw octree bounds |
| `r.debug.xray` | variable | debug | bool | 0 | `` | runtime | Draw debug overlays through geometry |
| `dump cluster` | command | dump | none |  | `` | runtime | Log the GPU cluster rendering and LOD snapshot |
| `dump memory` | command | dump | none |  | `` | runtime | Log a deterministic asset memory snapshot |
| `dump pak` | command | dump | none |  | `` | runtime | Log mounted pak summaries |
| `dump streaming` | command | dump | none |  | `` | runtime | Log streaming pools and per-asset residency |
| `r.gi` | variable | gi | bool | 1 | `` | runtime | Enable adaptive-probe GI without changing scene data |
| `r.gi.debug` | variable | gi | int | 0 | `` | runtime | Override probe debug mode; zero disables debug display |
| `r.gi.skyocclusion` | variable | gi | bool | 1 | `` | runtime | Override probe sky occlusion without changing scene data |
| `log.filter` | variable | log | string | all | `` | runtime | Log levels to show: all, none, or a comma-separated subset of EROR,WARN,INFO,DBUG |
| `r.effect` | command | postprocess | none |  | `<name> [0\|1]` | runtime | Get or toggle a registered postprocess chain effect |
| `r.effect.param` | command | postprocess | none |  | `<name> <uniform> <value>` | runtime | Override a registered postprocess uniform with one to four comma-separated floats |
| `r.clustered` | variable | render | bool | 0 | `` | runtime | Enable clustered lighting |
| `r.clusterlod` | variable | render | bool | 0 | `` | runtime | Enable GPU cluster LOD rendering |
| `r.clusterlod.error` | variable | render | float | 1 | `` | runtime | Cluster LOD screen-space error threshold |
| `r.hdr` | variable | render | bool | 0 | `` | runtime | Enable HDR targets and ACES tonemapping |
| `r.renderthread` | variable | render | bool | 1 | `` | read-only,startup-only | Enable the render thread for startup; restart required |
| `r.rhi` | variable | render | string | opengl | `` | read-only,startup-only | RHI backend for startup; restart required |
| `r.tracy` | variable | render | bool | 1 | `` | runtime | Enable Tracy profiler collection |
| `r.vegetation.prez` | variable | render | bool | 1 | `` | runtime | Enable the vegetation depth pre-pass |
| `r.visibility` | variable | render | bool | 0 | `` | runtime | Enable visibility-buffer rendering |
| `r.visibility.threshold` | variable | render | float | 64 | `` | runtime | Software visibility small-triangle threshold in pixels |
| `r.csm` | variable | shadow | bool | 1 | `` | runtime | Enable cascaded shadow maps |
| `r.csm.far` | variable | shadow | float | 20000 | `` | runtime | Shadow distance in cm; zero uses the camera far plane |
| `r.csm.mapsize` | variable | shadow | int | 2048 | `` | runtime | Cascade depth map resolution |
| `r.csm.split` | variable | shadow | int | 4 | `` | runtime | Active cascade count |
| `r.csm.splitblend` | variable | shadow | float | 0.699999988 | `` | runtime | Blend linear and logarithmic cascade splits |
| `r.shadow.atlassize` | variable | shadow | int | 4096 | `` | runtime | Shadow atlas edge in texels |
| `r.shadow.dominantlight` | variable | shadow | string |  | `` | runtime | Node name of the directional light that casts shadows; empty selects by intensity |
| `r.shadow.maxpoint` | variable | shadow | int | 4 | `` | runtime | Shadow-casting point lights per frame |
| `r.shadow.maxspot` | variable | shadow | int | 4 | `` | runtime | Shadow-casting spot lights per frame |
| `r.shadow.mega` | variable | shadow | bool | 1 | `` | runtime | Render local-light shadows into one atlas |
| `r.shadow.updateinterval` | variable | shadow | int | 8 | `` | runtime | Frames between scheduled shadow tile refreshes; 0 refreshes every frame |
| `stat engine` | command | stat | none |  | `` | runtime | Engine live metrics |
| `stat memory` | command | stat | none |  | `` | runtime | Memory live metrics |
| `stat pak` | command | stat | none |  | `` | runtime | Pak live metrics |
| `stat rendering` | command | stat | none |  | `` | runtime | Rendering live metrics |
| `stat streaming` | command | stat | none |  | `` | runtime | Streaming live metrics |
| `r.streaming` | variable | streaming | bool | 1 | `` | runtime | Enable asynchronous texture and mesh streaming |
| `r.streaming.dwell` | variable | streaming | float | 2 | `` | runtime | Streaming promotion dwell in seconds |
| `r.streaming.evict` | variable | streaming | float | 0.200000003 | `` | runtime | Streaming eviction demand threshold |
| `r.streaming.flush` | command | streaming | none |  | `[0\|1]` | runtime | Flush pending streaming work; one forces full detail |
| `r.streaming.forcefulldetail` | variable | streaming | bool | 0 | `` | runtime | Force the finest streaming detail |
| `r.streaming.hiddengrace` | variable | streaming | float | 10 | `` | runtime | Hidden asset eviction grace in seconds |
| `r.streaming.meshpoolmib` | variable | streaming | int | 256 | `` | runtime | Mesh streaming pool size in MiB |
| `r.streaming.pause` | variable | streaming | bool | 0 | `` | runtime | Pause streaming promotion and eviction |
| `r.streaming.poolmib` | variable | streaming | int | 512 | `` | runtime | Shared streaming pool size in MiB |
| `r.streaming.promote` | variable | streaming | float | 0.649999976 | `` | runtime | Streaming promotion demand threshold |
| `r.streaming.separatepools` | variable | streaming | bool | 0 | `` | runtime | Use separate texture and mesh pool budgets |
| `r.streaming.texturepoolmib` | variable | streaming | int | 256 | `` | runtime | Texture streaming pool size in MiB |
