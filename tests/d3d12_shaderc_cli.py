#!/usr/bin/env python3
"""Headless furye-cli shaderc D3D12 report and failure tests (stdlib only).

Checks the task-2.7 matrix contract: every expected permutation either compiles to
validated signed DXIL + sidecar or the command exits nonzero with every failure
named by shader, stage, permutation, profile, and operation.

Usage:
  python tests/d3d12_shaderc_cli.py --fury <path-to-furye-cli> [--work-dir <dir>]
  python tests/d3d12_shaderc_cli.py --fury <dxc-off-furye-cli> --expect-compiled-out
"""

import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import subprocess
import sys

REPO = Path(__file__).resolve().parent.parent
EXAMPLES = REPO / "examples"

ENTRY_RE = re.compile(
    r"^\[shaderc\] d3d12 role=(\S+) shader=(\S+) permutation=\[(.*)\] profile=(\S+) artifacts=(\S+)$",
    re.MULTILINE)
PERM_SUMMARY_RE = re.compile(
    r"^\[shaderc\] d3d12 permutations: validated=(\d+) failed=(\d+) "
    r"core=(\d+) feature-profile=(\d+) fallback=(\d+)$", re.MULTILINE)
DXIL_SUMMARY_RE = re.compile(
    r"^\[shaderc\] d3d12 dxil artifacts: total=(\d+) core=(\d+) "
    r"orientation-offscreen=(\d+) \(sm_6_0=(\d+) sm_6_6=(\d+)\) "
    r"feature-profile=(\d+) fallback=(\d+)$", re.MULTILINE)
REFL_SUMMARY_RE = re.compile(r"^\[shaderc\] d3d12 sidecar artifacts: refl=(\d+)$", re.MULTILINE)
OK_RE = re.compile(r"^furye-cli shaderc --all OK: (\d+) shader/target compilations \((\d+) expected\)$", re.MULTILINE)
FAIL_CTX_RE = re.compile(r"shader=(\S+) stage=(\S+) permutation=\[(.*?)\] profile=(\S+) operation=(\S+):")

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


def d3d12_visibility_entry(path, defines):
    return path in ("Resource/Shader/VisibilityHardware.glsl", "Resource/Shader/VisibilitySoftware.glsl") \
        or any(define.startswith("VISIBILITY_") for define in defines)


def expected_matrix_keys():
    """Independent mirror of CollectShaderWork dedup keys -> (shader, permutation_label)."""
    seen = set()
    work = []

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
        work.append((path, perm, compute, list(defines)))

    pipelines = ["Resource/Pipeline/DeferredLightingLambert.json"]
    pbr = "Resource/Pipeline/DeferredLightingPBR.json"
    if pbr != pipelines[0]:
        pipelines.append(pbr)
    for pipe in pipelines:
        doc = json.loads((EXAMPLES / pipe).read_text(encoding="utf-8"))
        for entry in doc.get("shaders", []):
            if not isinstance(entry, dict) or "path" not in entry:
                continue
            add_file(entry["path"], entry.get("defines", []), entry.get("stage") == "compute")

    initial = list(work)
    for shader, perm, compute, defines in initial:
        if "/GBuffer" in shader:
            add_file(shader, defines + ["CLUSTER_BASE_INSTANCE"])

    for path, defs in DYNAMIC_SHADERS:
        add_file(path, defs)
    add_file("Resource/Shader/ClusterAssign.glsl", [], True)
    for name in ("ClusterSelect", "ClusterCull"):
        sig = name + "|stage=compute"
        if sig not in seen:
            seen.add(sig)
            work.append((name, "stage=compute", True, []))
    for name in ("DebugShader", "EditorGridShader"):
        sig = name + "|inline-graphics"
        if sig not in seen:
            seen.add(sig)
            work.append((name, "", False, []))
    for p in sorted((EXAMPLES / "Resource/PostProcess").glob("*.json")):
        doc = json.loads(p.read_text(encoding="utf-8"))
        if not isinstance(doc, dict) or not isinstance(doc.get("shader"), str):
            continue
        add_file(doc["shader"], [])
        add_file(doc["shader"], ["LDR"])

    keys = {(s, perm if perm else "<default>") for s, perm, _, _ in work}
    assert len(keys) == len(work), "expected matrix key collision"
    return keys


def run_cli(fury, rhi, env_extra=None, space_form=False):
    args = [str(fury), "shaderc", "--all", "--rhi", rhi] if space_form else [str(fury), "shaderc", "--all", "--rhi=" + rhi]
    env = dict(os.environ)
    env.pop("FURY_SHADERC_INJECT_FAILURE", None)
    if env_extra:
        env.update(env_extra)
    return subprocess.run(args, cwd=EXAMPLES, env=env, capture_output=True, text=True, timeout=1800)


def parse_report(stdout):
    entries = [
        {"role": m.group(1), "shader": m.group(2), "permutation": m.group(3),
         "profile": m.group(4), "artifacts": m.group(5).split(",")}
        for m in ENTRY_RE.finditer(stdout)
    ]
    pm = PERM_SUMMARY_RE.search(stdout)
    dm = DXIL_SUMMARY_RE.search(stdout)
    rm = REFL_SUMMARY_RE.search(stdout)
    assert pm and dm and rm, "missing D3D12 summary lines in stdout:\n" + stdout[-4000:]
    perm_summary = {"validated": int(pm.group(1)), "failed": int(pm.group(2)),
                    "core": int(pm.group(3)), "feature_profile": int(pm.group(4)), "fallback": int(pm.group(5))}
    dxil_summary = {"total": int(dm.group(1)), "core": int(dm.group(2)),
                    "offscreen": int(dm.group(3)), "offscreen_sm60": int(dm.group(4)),
                    "offscreen_sm66": int(dm.group(5)), "feature_profile": int(dm.group(6)),
                    "fallback": int(dm.group(7))}
    return entries, perm_summary, dxil_summary, int(rm.group(1))


def check_validated_entries(entries, perm_summary, dxil_summary, refl_count):
    assert perm_summary["validated"] == len(entries)
    seen = set()
    role_counts = {"core": 0, "feature-profile": 0, "fallback": 0}
    core_dxil = feature_dxil = fallback_dxil = off60 = off66 = 0
    compute_count = graphics_count = 0
    for e in entries:
        key = (e["shader"], e["permutation"])
        assert key not in seen, "duplicate entry %r" % (key,)
        seen.add(key)
        role = e["role"]
        assert role in role_counts, "unexpected role %r" % role
        role_counts[role] += 1
        arts = e["artifacts"]
        compute = ".comp.dxil" in arts
        sm66 = role == "feature-profile"
        if compute:
            compute_count += 1
            assert arts == [".comp.dxil", ".refl"], "compute artifacts wrong: %r" % arts
            assert e["profile"] == ("cs_6_6" if sm66 else "cs_6_0"), e
            n_primary = 1
        else:
            graphics_count += 1
            assert arts == [".vert.dxil", ".frag.dxil", ".vert.offscreen.dxil", ".refl"], \
                "graphics artifacts wrong (offscreen required): %r" % arts
            assert e["profile"] == ("vs_6_6,ps_6_6" if sm66 else "vs_6_0,ps_6_0"), e
            n_primary = 2
            if sm66:
                off66 += 1
            else:
                off60 += 1
        if role == "core":
            assert not sm66
            core_dxil += n_primary
        elif role == "feature-profile":
            assert sm66
            feature_dxil += n_primary
        else:
            fallback_dxil += n_primary

    assert role_counts["core"] == perm_summary["core"]
    assert role_counts["feature-profile"] == perm_summary["feature_profile"]
    assert role_counts["fallback"] == perm_summary["fallback"]
    assert core_dxil == dxil_summary["core"] and feature_dxil == dxil_summary["feature_profile"]
    assert fallback_dxil == dxil_summary["fallback"]
    assert off60 == dxil_summary["offscreen_sm60"] and off66 == dxil_summary["offscreen_sm66"]
    assert dxil_summary["offscreen"] == graphics_count == off60 + off66
    assert dxil_summary["total"] == core_dxil + feature_dxil + fallback_dxil + off60 + off66
    assert refl_count == len(entries)
    return {"compute_permutations": compute_count, "graphics_permutations": graphics_count,
            "roles": role_counts, "dxil": dxil_summary, "refl": refl_count}


def parse_failure_lines(stderr):
    lines = [ln.strip() for ln in stderr.splitlines() if ln.strip().startswith("shader=")]
    parsed = []
    for ln in lines:
        m = FAIL_CTX_RE.search(ln)
        assert m, "failure line missing required fields: " + ln
        parsed.append({"shader": m.group(1), "stage": m.group(2), "permutation": m.group(3),
                       "profile": m.group(4), "operation": m.group(5), "line": ln})
    return parsed


def check_d3d12_coverage(entries):
    shaders = {e["shader"] for e in entries}
    for required in (
        "Resource/Shader/ClusterAssign.glsl",
        "Resource/Shader/Lambert/GBuffer.glsl",
    ):
        assert required in shaders, "missing required shader in validated matrix: " + required
    assert any(e["profile"] == "cs_6_0" for e in entries), "SM6.0 compute missing from validated"


def check_matrix_outcome(proc, expected_keys):
    entries, perm_summary, dxil_summary, refl_count = parse_report(proc.stdout)
    stats = check_validated_entries(entries, perm_summary, dxil_summary, refl_count)
    entry_keys = {(e["shader"], e["permutation"]) for e in entries}
    failures = parse_failure_lines(proc.stderr)
    fail_keys = {(f["shader"], f["permutation"]) for f in failures}
    assert len(fail_keys) == len(failures) == perm_summary["failed"], \
        "failure line count / uniqueness disagrees with summary: %d lines vs failed=%d" % (len(failures), perm_summary["failed"])
    assert entry_keys.isdisjoint(fail_keys), "failed permutation also claimed validated"
    assert entry_keys | fail_keys == expected_keys, (
        "matrix coverage mismatch: validated=%d failed=%d expected=%d missing=%d unexpected=%d" % (
            len(entry_keys), len(fail_keys), len(expected_keys),
            len(expected_keys - (entry_keys | fail_keys)), len((entry_keys | fail_keys) - expected_keys)))

    ok = OK_RE.search(proc.stdout)
    if perm_summary["failed"] > 0:
        assert proc.returncode != 0, "failures present but command exited 0"
        assert ok is None and "shaderc --all OK" not in proc.stdout
        assert "furye-cli shaderc --all: FAIL" in proc.stderr
    else:
        assert proc.returncode == 0, "zero failures but exit=%d stderr=%s" % (proc.returncode, proc.stderr[-2000:])
        assert ok is not None, "missing OK line on full success"
        assert int(ok.group(1)) == int(ok.group(2)) == len(expected_keys), (ok.group(1), ok.group(2))
        assert "[shaderc] excluded" not in proc.stdout, "d3d12-only run must not exclude native permutations"
        check_d3d12_coverage(entries)

    reasons = Counter(f["line"].split("operation=", 1)[1].split(": ", 2)[-1] for f in failures)
    return {
        "exit": proc.returncode,
        "matrix_state": "all-compiled" if perm_summary["failed"] == 0 else "named-failures",
        "expected_permutations": len(expected_keys),
        "validated": perm_summary["validated"],
        "failed": perm_summary["failed"],
        "failure_reasons": dict(reasons.most_common(5)),
        **stats,
    }


def save_run(work_dir, name, proc):
    (work_dir / (name + ".stdout.log")).write_text(proc.stdout, encoding="utf-8")
    (work_dir / (name + ".stderr.log")).write_text(proc.stderr, encoding="utf-8")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--fury", type=Path, required=True, help="Path to furye-cli executable")
    ap.add_argument("--work-dir", type=Path, default=REPO / "test-artifacts" / "d3d12-shaderc-cli-test")
    ap.add_argument("--expect-compiled-out", action="store_true",
                    help="Run only the FURY_WITH_DXC=OFF compiled-out CLI check")
    args = ap.parse_args()

    fury = args.fury.resolve()
    work_dir = args.work_dir.resolve()
    work_dir.mkdir(parents=True, exist_ok=True)
    expected_keys = expected_matrix_keys()
    results = {"expected_d3d12_matrix_size": len(expected_keys)}

    if args.expect_compiled_out:
        proc = run_cli(fury, "d3d12")
        save_run(work_dir, "compiled-out", proc)
        assert proc.returncode != 0, "expected nonzero exit for compiled-out d3d12"
        assert "d3d12" in proc.stderr and "FURY_WITH_DXC" in proc.stderr, proc.stderr
        print("OK compiled-out d3d12 rejected: exit=%d stderr=%s" % (proc.returncode, proc.stderr.strip().splitlines()[-1]))
        return 0

    pure = run_cli(fury, "d3d12")
    save_run(work_dir, "valid-d3d12", pure)
    pure_info = check_matrix_outcome(pure, expected_keys)
    results["pure_d3d12"] = pure_info
    (work_dir / "d3d12-report.json").write_text(json.dumps(pure_info, indent=2), encoding="utf-8")
    print("d3d12 matrix: %s" % json.dumps(pure_info))

    mixed = run_cli(fury, "d3d12,vulkan", space_form=True)
    save_run(work_dir, "mixed-d3d12-vulkan", mixed)
    m_entries, m_perm, m_dxil, m_refl = parse_report(mixed.stdout)
    check_validated_entries(m_entries, m_perm, m_dxil, m_refl)
    m_failures = parse_failure_lines(mixed.stderr)
    assert {(e["shader"], e["permutation"]) for e in m_entries} == \
           {(e["shader"], e["permutation"]) for e in parse_report(pure.stdout)[0]}, "mixed D3D12 validated set differs"
    assert m_perm["failed"] == pure_info["failed"] and len(m_failures) == m_perm["failed"]
    assert mixed.returncode == pure.returncode
    if pure.returncode == 0:
        mok = OK_RE.search(mixed.stdout)
        assert mok and int(mok.group(1)) == int(mok.group(2)) == 2 * len(expected_keys)
    results["mixed_d3d12_vulkan"] = {"exit": mixed.returncode, "d3d12_validated": m_perm["validated"],
                                     "d3d12_failed": m_perm["failed"]}
    print("OK mixed d3d12,vulkan contract: %s" % json.dumps(results["mixed_d3d12_vulkan"]))

    for label, bad_target in (("unknown", "bogus"), ("unknown-mixed", "d3d12,bogus")):
        bad = run_cli(fury, bad_target)
        save_run(work_dir, label, bad)
        assert bad.returncode != 0, "expected nonzero exit for --rhi=%s" % bad_target
        assert "unknown --rhi backend 'bogus'" in bad.stderr, bad.stderr
        assert "d3d12" in bad.stderr, "target parser error must list d3d12: " + bad.stderr
        results[label] = {"exit": bad.returncode}
    print("OK unknown targets rejected")

    inject = run_cli(fury, "d3d12", env_extra={"FURY_SHADERC_INJECT_FAILURE": "ClusterAssign"})
    save_run(work_dir, "injected-failure", inject)
    assert inject.returncode != 0, "injected failure must exit nonzero"
    assert "shaderc --all OK" not in inject.stdout
    i_entries, i_perm, i_dxil, i_refl = parse_report(inject.stdout)
    check_validated_entries(i_entries, i_perm, i_dxil, i_refl)
    all_failures = parse_failure_lines(inject.stderr)
    assert i_perm["failed"] == pure_info["failed"] + 1 and len(all_failures) == i_perm["failed"]
    assert i_perm["validated"] == len(expected_keys) - i_perm["failed"] and len(i_entries) == i_perm["validated"]
    injected_lines = [f for f in all_failures if "injected failure via FURY_SHADERC_INJECT_FAILURE" in f["line"]]
    assert len(injected_lines) == 1, "expected 1 injected failure, got %d" % len(injected_lines)
    assert {f["profile"] for f in injected_lines} == {"cs_6_0"}
    assert all(f["operation"] == "ValidateD3d12Dxil" for f in injected_lines)
    fail_keys = {(f["shader"], f["permutation"]) for f in all_failures}
    assert len(fail_keys) == len(all_failures)
    assert fail_keys.isdisjoint({(e["shader"], e["permutation"]) for e in i_entries})
    results["injected_failure"] = {"exit": inject.returncode, "failed": i_perm["failed"],
                                   "validated": i_perm["validated"],
                                   "injected_profiles": sorted({f["profile"] for f in injected_lines})}
    print("OK injected failures: %s" % json.dumps(results["injected_failure"]))

    (work_dir / "summary.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
