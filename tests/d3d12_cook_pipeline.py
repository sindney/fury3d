#!/usr/bin/env python3
"""Headless furye-cli cook --rhi=d3d12 manifest and DDC integration test (stdlib only).

Cooks a minimal texture-free scene into an isolated DDC and asserts the D3D12-only
manifest contract: 201 core permutations,
597 permutation DXIL + 201 .refl + 1 native-conversion DXIL = 799 entries,
per-entry role/profile/artifact_role metadata, D3D12-only backends/extensions, non-empty DXBC DXIL / sidecar files in DDC, and
the [cook] d3d12 stdout count summaries.

Usage:
  python -I tests/d3d12_cook_pipeline.py --furye-cli <path-to-furye-cli> [--work-dir <dir>]
"""

import argparse
from collections import Counter
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys

REPO = Path(__file__).resolve().parent.parent
EXAMPLES = REPO / "examples"

EXPECTED_PERM_ROLES = {"core": 201, "feature-profile": 0, "fallback": 0}
EXPECTED_PRIMARY_BY_ROLE = {"core": 399, "feature-profile": 0, "fallback": 0}
EXPECTED_OFFSCREEN_BY_ROLE = {"core": 198, "feature-profile": 0, "fallback": 0}
EXPECTED_OFFSCREEN_SM = {"sm_6_0": 198}
EXPECTED_TOTAL_DXIL = 597
EXPECTED_TOTAL_ENTRIES = 799

SUFFIXES = (".vert.offscreen.dxil", ".vert.dxil", ".frag.dxil", ".comp.dxil", ".refl")
ARTIFACT_ROLE_FOR_SUFFIX = {
    ".vert.dxil": "primary",
    ".frag.dxil": "primary",
    ".comp.dxil": "primary",
    ".vert.offscreen.dxil": "orientation-offscreen",
    ".refl": "reflection",
}

PERM_SUMMARY_RE = re.compile(
    r"^\[cook\] d3d12 permutations: total=(\d+) core=(\d+) feature-profile=(\d+) fallback=(\d+)$",
    re.MULTILINE)
DXIL_SUMMARY_RE = re.compile(
    r"^\[cook\] d3d12 dxil artifacts: total=(\d+) core=(\d+) "
    r"orientation-offscreen=(\d+) \(sm_6_0=(\d+) sm_6_6=(\d+)\) "
    r"feature-profile=(\d+) fallback=(\d+)$", re.MULTILINE)
REFL_SUMMARY_RE = re.compile(r"^\[cook\] d3d12 sidecar artifacts: refl=(\d+)$", re.MULTILINE)

DYNAMIC_SHADERS = [
    ("Resource/Shader/Terrain/DrawTerrain.glsl", []),
    ("Resource/Shader/Lambert/Particle.glsl", []),
    ("Resource/Shader/Lambert/Particle.glsl", ["SHADOW"]),
    ("Resource/Shader/Atmosphere/TransmittanceLut.glsl", []),
    ("Resource/Shader/Atmosphere/MultiScatterLut.glsl", []),
    ("Resource/Shader/Atmosphere/SkyViewLut.glsl", []),
    ("Resource/Shader/Atmosphere/AmbientSH.glsl", []),
    ("Resource/Shader/Atmosphere/CameraVolume.glsl", []),
    ("Resource/Shader/Atmosphere/VolumetricClouds.glsl", []),
    ("Resource/Shader/Atmosphere/CloudNoiseGen.glsl", []),
    ("Resource/Shader/GBufferPreview.glsl", []),
    ("Resource/Shader/Probe/SH9Golden.glsl", []),
    ("Resource/Shader/GameUI.glsl", []),
    ("Resource/Shader/ClusterGridDebug.glsl", []),
    ("Resource/Shader/ClusterLightCountDebug.glsl", []),
]

BUILD_SCENE_LUA = """local out = arg and arg[1]
if not out or out == "" then
    io.stderr:write("expected scene output path\\n")
    error("missing scene output path")
end
local scene = Scene.Create("d3d12_cook", "")
Scene.SetActive(scene)
scene:GetRenderSettings():SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
if not FileUtil.SaveFile(scene, out) then
    io.stderr:write("SaveFile failed\\n")
    error("SaveFile failed")
end
print("build_scene: saved " .. out)
"""


def d3d12_visibility_entry(path, defines):
    return path in ("Resource/Shader/VisibilityHardware.glsl", "Resource/Shader/VisibilitySoftware.glsl") \
        or any(define.startswith("VISIBILITY_") for define in defines)


def expected_work():
    """Independent mirror of CollectShaderWork -> {(shader, permutation): record}."""
    seen = set()
    items = []

    def add_file(path, defines, compute=False):
        if d3d12_visibility_entry(path, defines):
            return
        sig = "|".join([path] + list(defines)) + ("|stage=compute" if compute else "")
        if sig in seen:
            return
        seen.add(sig)
        perm = ",".join(defines)
        if compute:
            perm = perm + ("," if perm else "") + "stage=compute"
        items.append((path, perm, compute, list(defines)))

    for pipe in ("Resource/Pipeline/DeferredLightingLambert.json",
                 "Resource/Pipeline/DeferredLightingPBR.json"):
        doc = json.loads((EXAMPLES / pipe).read_text(encoding="utf-8"))
        for entry in doc.get("shaders", []):
            if not isinstance(entry, dict) or "path" not in entry:
                continue
            add_file(entry["path"], entry.get("defines", []), entry.get("stage") == "compute")

    for shader, perm, compute, defines in list(items):
        if "/GBuffer" in shader:
            add_file(shader, defines + ["CLUSTER_BASE_INSTANCE"])

    for path, defs in DYNAMIC_SHADERS:
        add_file(path, defs)
    add_file("Resource/Shader/ClusterAssign.glsl", [], True)
    for name in ("ClusterSelect", "ClusterCull"):
        add_file(name, [], True)
    for name in ("DebugShader", "EditorGridShader"):
        sig = name + "|inline-graphics"
        if sig not in seen:
            seen.add(sig)
            items.append((name, "", False, []))
    for p in sorted((EXAMPLES / "Resource/PostProcess").glob("*.json")):
        doc = json.loads(p.read_text(encoding="utf-8"))
        if not isinstance(doc, dict) or not isinstance(doc.get("shader"), str):
            continue
        add_file(doc["shader"], [])
        add_file(doc["shader"], ["LDR"])

    out = {}
    for shader, perm, compute, defines in items:
        key = (shader, perm)
        assert key not in out, "expected matrix key collision: %r" % (key,)
        out[key] = {
            "shader": shader, "permutation": perm, "compute": compute,
            "model": 60, "role": "core",
            "suffixes": {s: ARTIFACT_ROLE_FOR_SUFFIX[s] for s in (
                (".comp.dxil", ".refl") if compute else
                (".vert.dxil", ".frag.dxil", ".vert.offscreen.dxil", ".refl"))},
        }
    return out


def check_expected_matrix(records):
    roles = Counter(r["role"] for r in records.values())
    assert {role: roles[role] for role in EXPECTED_PERM_ROLES} == EXPECTED_PERM_ROLES, "expected permutation roles %r != %r" % (dict(roles), EXPECTED_PERM_ROLES)
    primary = Counter()
    offscreen = Counter()
    offscreen_sm = Counter()
    for r in records.values():
        primary[r["role"]] += sum(1 for s in r["suffixes"] if s != ".refl" and ARTIFACT_ROLE_FOR_SUFFIX[s] == "primary")
        n_off = sum(1 for s in r["suffixes"] if s == ".vert.offscreen.dxil")
        offscreen[r["role"]] += n_off
        if n_off:
            offscreen_sm["sm_6_6" if r["model"] == 66 else "sm_6_0"] += 1
    assert {role: primary[role] for role in EXPECTED_PRIMARY_BY_ROLE} == EXPECTED_PRIMARY_BY_ROLE, dict(primary)
    assert {role: offscreen[role] for role in EXPECTED_OFFSCREEN_BY_ROLE} == EXPECTED_OFFSCREEN_BY_ROLE, dict(offscreen)
    assert dict(offscreen_sm) == EXPECTED_OFFSCREEN_SM, dict(offscreen_sm)
    assert sum(primary.values()) + sum(offscreen.values()) == EXPECTED_TOTAL_DXIL
    assert len(records) + EXPECTED_TOTAL_DXIL + 1 == EXPECTED_TOTAL_ENTRIES


def build_fixture(furye_cli, work_dir, env):
    lua_path = work_dir / "build_scene.lua"
    scene_path = work_dir / "scene.json"
    lua_path.write_text(BUILD_SCENE_LUA, encoding="utf-8", newline="\n")
    if scene_path.exists():
        scene_path.unlink()
    proc = subprocess.run(
        [str(furye_cli), "exec-script", str(lua_path), str(scene_path)],
        cwd=EXAMPLES, env=env, capture_output=True, text=True, timeout=300)
    (work_dir / "build_scene.stdout.log").write_text(proc.stdout, encoding="utf-8")
    (work_dir / "build_scene.stderr.log").write_text(proc.stderr, encoding="utf-8")
    assert proc.returncode == 0 and scene_path.is_file(), (
        "fixture scene creation failed (exit %d):\n%s\n%s" % (proc.returncode, proc.stdout[-2000:], proc.stderr[-2000:]))
    return scene_path


def suffix_of(ddc):
    for s in SUFFIXES:
        if ddc.endswith(s):
            return s
    raise AssertionError("unexpected shader artifact extension: " + ddc)


def check_cook_stdout(stdout):
    pm = PERM_SUMMARY_RE.search(stdout)
    dm = DXIL_SUMMARY_RE.search(stdout)
    rm = REFL_SUMMARY_RE.search(stdout)
    assert pm and dm and rm, "missing [cook] d3d12 summary lines in stdout:\n" + stdout[-4000:]
    perm_counts = {"core": int(pm.group(2)), "feature-profile": int(pm.group(3)), "fallback": int(pm.group(4))}
    dxil = {"total": int(dm.group(1)), "core": int(dm.group(2)), "offscreen": int(dm.group(3)),
            "sm_6_0": int(dm.group(4)), "sm_6_6": int(dm.group(5)),
            "feature-profile": int(dm.group(6)), "fallback": int(dm.group(7))}
    assert int(pm.group(1)) == 201 and perm_counts == EXPECTED_PERM_ROLES, (pm.group(0), perm_counts)
    assert dxil == {
        "total": EXPECTED_TOTAL_DXIL, "core": EXPECTED_PRIMARY_BY_ROLE["core"],
        "offscreen": EXPECTED_OFFSCREEN_SM["sm_6_0"],
        "sm_6_0": EXPECTED_OFFSCREEN_SM["sm_6_0"], "sm_6_6": 0,
        "feature-profile": EXPECTED_PRIMARY_BY_ROLE["feature-profile"],
        "fallback": EXPECTED_PRIMARY_BY_ROLE["fallback"],
    }, dxil
    assert int(rm.group(1)) == 201, rm.group(0)
    assert "[cook] d3d12 backend resources: native-conversion=1 profile=cs_6_0" in stdout


def check_profile(entry, suffix, rec):
    value = entry.get("profile")
    assert isinstance(value, str), "missing or non-string profile metadata: %r" % value
    profs = {p.strip() for p in value.split(",") if p.strip()}
    vs = "vs_6_%d" % (0 if rec["model"] == 60 else 6)
    ps = "ps_6_%d" % (0 if rec["model"] == 60 else 6)
    cs = "cs_6_%d" % (0 if rec["model"] == 60 else 6)
    if rec["compute"]:
        allowed = [{cs}]
    elif suffix == ".vert.dxil" or suffix == ".vert.offscreen.dxil":
        allowed = [{vs}, {vs, ps}]
    elif suffix == ".frag.dxil":
        allowed = [{ps}, {vs, ps}]
    else:
        allowed = [{vs, ps}]
    assert profs in allowed, "wrong profile %r for %s (%s %s), expected one of %r" % (
        sorted(profs), suffix, rec["shader"], rec["permutation"], [sorted(a) for a in allowed])


def check_sidecar_linkage(path, doc):
    assert doc.get("bindingSchema") == 13, (path, doc.get("bindingSchema"))
    stages = doc.get("stages", [])
    vertex = next((stage for stage in stages if stage.get("stage") == 1), None)
    fragment = next((stage for stage in stages if stage.get("stage") == 2), None)
    if vertex is None or fragment is None:
        return
    outputs = {(item["name"], item["index"]): item for item in vertex.get("outputs", [])}
    for item in fragment.get("inputs", []):
        if item.get("systemValueType", 0) != 0:
            continue
        output = outputs.get((item["name"], item["index"]))
        assert output is not None and output["reg"] == item["reg"] \
            and output["componentType"] == item["componentType"] \
            and (item["mask"] & ~output["mask"]) == 0, (
                "VS/PS linkage mismatch in %s: %r vs %r" % (path, output, item))


def check_manifest(manifest_path, ddc_root, records):
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    assert isinstance(manifest, dict), "manifest root is not an object"
    assert manifest.get("unresolved") == [], "unresolved assets reported: %r" % manifest.get("unresolved")

    for top_key, value in manifest.items():
        if isinstance(value, list):
            for item in value:
                if isinstance(item, dict) and "backend" in item:
                    assert item["backend"] == "d3d12", (
                        "non-d3d12 backend entry in manifest.%s: %r" % (top_key, item))

    entries = manifest.get("shaders")
    assert isinstance(entries, list) and entries, "manifest has no shaders entries"
    assert len(entries) == EXPECTED_TOTAL_ENTRIES, (
        "expected %d shader manifest entries, got %d" % (EXPECTED_TOTAL_ENTRIES, len(entries)))

    seen_perm_suffix = set()
    seen_ddc = set()
    perm_roles = {}
    by_cat_role = Counter()
    off_sm = Counter()
    dxil_count = 0
    refl_count = 0
    native_conversion_count = 0

    for e in entries:
        assert isinstance(e, dict), "non-object entry in shaders"
        for field in ("key", "ddc", "shader", "permutation", "backend"):
            assert isinstance(e.get(field), str), "entry missing string field %s: %r" % (field, e)
        assert e["backend"] == "d3d12", "non-d3d12 shader entry: %r" % e["backend"]
        ddc = e["ddc"]
        pp = PurePosixPath(ddc)
        assert not pp.is_absolute() and ".." not in pp.parts and "\\" not in ddc and ":" not in ddc, (
            "unsafe ddc relative path: " + ddc)
        assert e["key"] == "DDC/" + ddc, "key != DDC/<ddc>: %r vs %r" % (e["key"], ddc)
        assert ddc not in seen_ddc, "duplicate ddc path in manifest: " + ddc
        seen_ddc.add(ddc)

        disk = ddc_root.joinpath(*pp.parts)
        assert disk.is_file(), "manifest DDC artifact missing on disk: " + str(disk)
        size = disk.stat().st_size
        assert size > 0, "manifest DDC artifact is empty: " + str(disk)

        suffix = suffix_of(ddc)
        if suffix == ".refl":
            refl_count += 1
            check_sidecar_linkage(disk, json.loads(disk.read_text(encoding="utf-8")))
        else:
            dxil_count += 1
            with open(disk, "rb") as fh:
                magic = fh.read(4)
            assert magic == b"DXBC", "DXIL container magic %r != b'DXBC' in %s" % (magic, disk)

        if e["shader"] == "D3D12IndirectConversion":
            native_conversion_count += 1
            assert e["permutation"] == "version=1", e
            assert suffix == ".comp.dxil", e
            assert e.get("role") == "native-conversion", e
            assert e.get("profile") == "cs_6_0", e
            assert e.get("artifact_role") == "primary", e
            continue

        pkey = (e["shader"], e["permutation"])
        assert pkey in records, "unexpected (shader, permutation) not in expected matrix: %r" % (pkey,)
        rec = records[pkey]
        assert suffix in rec["suffixes"], "unexpected artifact %s for permutation %r (compute=%s)" % (
            suffix, pkey, rec["compute"])
        ps_key = (pkey, suffix)
        assert ps_key not in seen_perm_suffix, "duplicate artifact kind %s for %r" % (suffix, pkey)
        seen_perm_suffix.add(ps_key)

        prev_role = perm_roles.setdefault(pkey, e.get("role"))
        assert prev_role == e.get("role"), "inconsistent role across artifacts of %r" % (pkey,)
        assert e.get("role") == rec["role"], "wrong role %r for %r (expected %r)" % (
            e.get("role"), pkey, rec["role"])

        expected_ar = rec["suffixes"][suffix]
        actual_ar = e.get("artifact_role")
        assert actual_ar == expected_ar, "wrong artifact_role %r for %s (%r), expected %r" % (
            actual_ar, ddc, pkey, expected_ar)

        check_profile(e, suffix, rec)
        by_cat_role[(expected_ar, rec["role"])] += 1
        if expected_ar == "orientation-offscreen":
            off_sm["sm_6_6" if rec["model"] == 66 else "sm_6_0"] += 1

    assert len(perm_roles) == len(records) == 201, "permutation coverage incomplete: %d" % len(perm_roles)
    assert native_conversion_count == 1, "expected one native-conversion resource, got %d" % native_conversion_count
    assert dxil_count == EXPECTED_TOTAL_DXIL + 1 and refl_count == 201, (dxil_count, refl_count)
    assert dict(off_sm) == EXPECTED_OFFSCREEN_SM, "offscreen profile split mismatch: %r" % dict(off_sm)

    expected_by_cat_role = Counter()
    for r in records.values():
        expected_by_cat_role[("reflection", r["role"])] += 1
        for suffix in (".vert.dxil", ".frag.dxil", ".comp.dxil"):
            if suffix in r["suffixes"]:
                expected_by_cat_role[("primary", r["role"])] += 1
        if ".vert.offscreen.dxil" in r["suffixes"]:
            expected_by_cat_role[("orientation-offscreen", r["role"])] += 1
    assert by_cat_role == expected_by_cat_role, (
        "category/role breakdown mismatch: got %r expected %r" % (dict(by_cat_role), dict(expected_by_cat_role)))

    return {
        "entries": len(entries),
        "permutations": len(perm_roles),
        "perm_roles": dict(Counter(rec["role"] for rec in records.values())),
        "dxil": dxil_count,
        "refl": refl_count,
        "native_conversion": native_conversion_count,
        "primary_by_role": {r: by_cat_role[("primary", r)] for r in EXPECTED_PERM_ROLES},
        "offscreen_by_role": {r: by_cat_role[("orientation-offscreen", r)] for r in EXPECTED_PERM_ROLES},
        "offscreen_profiles": dict(off_sm),
        "ddc_root": str(ddc_root),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--furye-cli", "--fury", dest="furye_cli", type=Path, required=True,
                    help="Path to DXC-enabled furye-cli")
    ap.add_argument("--work-dir", type=Path, default=REPO / "test-artifacts" / "d3d12-cook-pipeline-test",
                    help="Isolated work dir for scene fixture, DDC, manifest and logs")
    args = ap.parse_args()

    furye_cli = args.furye_cli.resolve()
    assert furye_cli.is_file(), "furye-cli not found at %s" % furye_cli

    work_dir = args.work_dir.resolve()
    ddc_root = work_dir / "ddc"
    manifest_path = work_dir / "scene.cookmanifest.json"
    if ddc_root.exists():
        shutil.rmtree(ddc_root)
    ddc_root.mkdir(parents=True, exist_ok=True)
    if manifest_path.exists():
        manifest_path.unlink()

    env = dict(os.environ)
    env.pop("FURY_SHADERC_INJECT_FAILURE", None)
    env["FURY_DDC"] = str(ddc_root)

    records = expected_work()
    check_expected_matrix(records)
    print("OK expected D3D12 matrix derivation: %d permutations, %d DXIL" % (len(records), EXPECTED_TOTAL_DXIL))

    scene_path = build_fixture(furye_cli, work_dir, env)
    cmd = [str(furye_cli), "cook", str(scene_path), "--rhi=d3d12",
           "--ddc", str(ddc_root), "--manifest", str(manifest_path)]
    proc = subprocess.run(cmd, cwd=EXAMPLES, env=env, capture_output=True, text=True, timeout=1800)
    (work_dir / "cook.stdout.log").write_text(proc.stdout, encoding="utf-8")
    (work_dir / "cook.stderr.log").write_text(proc.stderr, encoding="utf-8")
    assert proc.returncode == 0, (
        "cook --rhi=d3d12 exited %d (expected 0):\nstdout:\n%s\nstderr:\n%s\nlogs in %s" % (
            proc.returncode, proc.stdout[-3000:], proc.stderr[-3000:], work_dir))
    assert manifest_path.is_file(), "manifest not written at %s" % manifest_path

    check_cook_stdout(proc.stdout)
    info = check_manifest(manifest_path, ddc_root, records)
    (work_dir / "summary.json").write_text(json.dumps(info, indent=2), encoding="utf-8")
    print("OK D3D12-only cook manifest: " + json.dumps(info))
    return 0


if __name__ == "__main__":
    sys.exit(main())
