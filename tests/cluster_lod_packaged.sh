#!/usr/bin/env bash
# Package the tank fixture scene and render its tanks from pak-only assets.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
EXAMPLES="$REPO_ROOT/examples"
EXE_SUFFIX=""
DEFAULT_BACKENDS="metal vulkan"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) EXE_SUFFIX=".exe"; DEFAULT_BACKENDS="vulkan" ;;
    Linux*) DEFAULT_BACKENDS="vulkan" ;;
esac
read -r -a BACKENDS <<< "${PACKAGED_TEST_BACKENDS:-$DEFAULT_BACKENDS}"
RHI_LIST="${BACKENDS[*]}"
RHI_LIST="${RHI_LIST// /,}"
FURY="${FURY_BIN:-$EXAMPLES/fury$EXE_SUFFIX}"
FURYCLI="${FURY_CLI_BIN:-$EXAMPLES/furye-cli$EXE_SUFFIX}"
PYTHON="${PYTHON:-python3}"
OUT="${OUT_DIR:-/tmp/fury-cluster-lod-packaged}"
case "$OUT" in
    /*) ;;
    *) OUT="$PWD/$OUT" ;;
esac
case "$OUT" in
    ""|/|"$REPO_ROOT"|"$EXAMPLES")
        echo "packaged cluster test: unsafe output directory '$OUT'" >&2
        exit 1
        ;;
esac
KEEP="${PACKAGED_TEST_KEEP:-0}"

[ -x "$FURY" ] || { echo "packaged cluster test: $FURY not found" >&2; exit 1; }
[ -x "$FURYCLI" ] || { echo "packaged cluster test: $FURYCLI not found" >&2; exit 1; }

if [ -e "$OUT" ] && [ "${PACKAGED_TEST_REPLACE:-0}" != "1" ]; then
    echo "packaged cluster test: $OUT exists; set PACKAGED_TEST_REPLACE=1 to replace it" >&2
    exit 1
fi
rm -rf "$OUT"
mkdir -p "$OUT/iso" "$OUT/logs" "$OUT/ddc"
cp "$FURY" "$OUT/iso/fury$EXE_SUFFIX"
if [ -n "$EXE_SUFFIX" ]; then
    cp "$EXAMPLES"/*.dll "$OUT/iso/"
fi

# The packager keys every pak entry relative to its cwd and rejects scene
# paths outside it, so stage a temporary copy of the fixture inside
# examples/ and package that, exactly like the old feature-scene flow.
FIXTURE="$REPO_ROOT/tests/lua/_fixtures/tank_cluster"
STAGE="$EXAMPLES/Projects/tank_cluster_fixture"
rm -rf "$STAGE"
mkdir -p "$STAGE"
cp "$FIXTURE/tank_cluster.bin" "$FIXTURE/tank_cluster.config.json" "$FIXTURE"/*.jpg "$STAGE/"
trap 'rm -rf "$STAGE"' EXIT
SCENE="Projects/tank_cluster_fixture/tank_cluster.bin"

if ! (cd "$EXAMPLES" && FURY_DDC="$OUT/ddc" FURY_CLOD_ROOT="$EXAMPLES/Resource/ClusterLOD" \
        "$FURYCLI" package "$SCENE" --ddc "$OUT/ddc" --rhi="$RHI_LIST" \
        --output "$OUT/iso/tank_cluster.pak" > "$OUT/logs/package.log" 2>&1); then
    cat "$OUT/logs/package.log" >&2
    exit 1
fi

for backend in "${BACKENDS[@]}"; do
    for mode in dump shot; do
        log="$OUT/logs/${backend}_${mode}.log"
        args=(tank_cluster.pak "--rhi=$backend" --render-thread=1 --log-level=DBUG)
        if [ "$mode" = dump ]; then
            args+=(--gpu-dump "$OUT/${backend}-gpu-dump" --gpu-dump-frame 30)
        else
            args+=(--screenshot "$OUT/${backend}-frame30.png" --screenshot-frame 30)
        fi
        if ! (cd "$OUT/iso" && FURY_DDC="$OUT/empty-ddc" FURY_CLOD_ROOT="$OUT/empty-clod" \
                FURY_CLUSTER_LOD=1 \
                FURY_CAM=15,8,17,41.43,-15.82,5000 FURY_MAX_FPS=0 \
                ./fury$EXE_SUFFIX "${args[@]}" > "$log" 2>&1); then
            cat "$log" >&2
            exit 1
        fi
    done
done

"$PYTHON" -I - "$OUT" "${BACKENDS[*]}" <<'PY'
import pathlib, re, sys, os
out = pathlib.Path(sys.argv[1])
for backend in sys.argv[2].split():
    log = (out / "logs" / (backend + "_dump.log")).read_text(errors="replace")
    if "[EROR]" in log or "GLSL cross-compile failed" in log:
        raise SystemExit(backend + ": renderer or runtime shader error")
    image = out / (backend + "-frame30.png")
    if not image.is_file() or image.stat().st_size == 0:
        raise SystemExit(backend + ": missing screenshot")
    marker = "Cluster diagnostics frame=30"
    if backend == "vulkan" and "count=0" in log and os.environ.get("FURY_VISIBILITY_BUFFER") != "1":
        if marker in log:
            raise SystemExit("vulkan: cluster work ran without GPU-written indirect counts")
        print("vulkan: packaged legacy fallback PASS (indirect count unavailable)")
        continue
    if marker not in log:
        raise SystemExit(backend + ": missing frame-30 cluster diagnostics")
    stats = log[log.index(marker):]
    for key in ("selectionOverflow", "visibilityOverflow", "mismatches"):
        match = re.search(r"\b" + key + r"=([0-9]+)", stats)
        if not match or int(match.group(1)) != 0:
            raise SystemExit(backend + ": bad " + key)
    for key in ("instances", "batches", "selected", "visible", "drawnTriangles"):
        match = re.search(r"\b" + key + r"=([0-9]+)", stats)
        if not match or int(match.group(1)) == 0:
            raise SystemExit(backend + ": zero or missing " + key)
    commands_match = re.search(r"\bcommands=([0-9]+)", stats)
    if not commands_match:
        raise SystemExit(backend + ": missing commands")
    commands = int(commands_match.group(1))
    if os.environ.get("FURY_VISIBILITY_BUFFER") == "1":
        marker = "Visibility diagnostics frame=30"
        if marker not in log:
            raise SystemExit(backend + ": missing visibility diagnostics")
        visibility = log[log.index(marker):]
        def vnum(key):
            match = re.search(r"\b" + key + r"=([0-9]+)", visibility)
            if not match:
                raise SystemExit(backend + ": missing visibility " + key)
            return int(match.group(1))
        if vnum("requested") != 1 or vnum("active") != 1:
            raise SystemExit(backend + ": visibility did not activate")
        if vnum("softwareRecords") + vnum("hardwareRecords") != int(re.search(r"\bvisible=([0-9]+)", stats).group(1)):
            raise SystemExit(backend + ": visibility route count mismatch")
        if vnum("softwareTriangles") + vnum("hardwareTriangles") != int(re.search(r"\bdrawnTriangles=([0-9]+)", stats).group(1)):
            raise SystemExit(backend + ": visibility triangle count mismatch")
        if vnum("resolveBatches") == 0:
            raise SystemExit(backend + ": no visibility resolve batches")
        if commands != vnum("hardwareRecords"):
            raise SystemExit(backend + ": hardware command count mismatch")
        if vnum("compatibility32") and (vnum("hardwareRecords") != 0 or commands != 0):
            raise SystemExit(backend + ": compatibility mode submitted hardware draws")
    elif commands == 0:
        raise SystemExit(backend + ": zero commands")
    fallback = re.search(r"\bfallbackInstances=([0-9]+)", stats)
    if not fallback or int(fallback.group(1)) != 0:
        raise SystemExit(backend + ": unexpected legacy fallback")
    backend_name = "Metal" if backend == "metal" else "Vulkan"
    for shader in ("ClusterSelect", "ClusterCull"):
        expected = shader + ": " + backend_name + " compute shader DDC hit"
        if expected not in log:
            raise SystemExit(backend + ": missing cooked " + shader)
    if "_cluster: " + backend_name + " shader DDC hit" not in log:
        raise SystemExit(backend + ": missing cooked cluster GBuffer permutation")
    if os.environ.get("FURY_VISIBILITY_BUFFER") == "1":
        for shader in ("gbuffer_shader_visibility_resolve", "gbuffer_notexture_shader_visibility_resolve"):
            if shader + ": " + backend_name + " shader DDC hit" not in log:
                raise SystemExit(backend + ": missing cooked " + shader)
        if backend == "vulkan" and "VisibilitySoftware32: Vulkan compute shader DDC hit" not in log:
            raise SystemExit("vulkan: missing cooked VisibilitySoftware32")
    print(backend + ": packaged cluster rendering PASS")
print("packaged tank: supported backends PASS; unsupported Vulkan uses legacy fallback")
PY

if [ "$KEEP" != "1" ]; then
    find "$OUT" -mindepth 1 -maxdepth 1 ! -name 'logs' ! -name '*-frame30.png' ! -name 'summary.txt' -exec rm -rf {} +
fi
printf '%s\n' "packaged tank: PASS" "artifacts: $OUT" | tee "$OUT/summary.txt"
