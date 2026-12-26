#!/usr/bin/env python3
"""Headless furye-cli cook/package/shaderc D3D12 CLI contract tests (stdlib only).

Checks task-3.5 CLI behavior without duplicating the full shaderc matrix report or
the per-entry DXIL manifest audit:
  - cook/package/shaderc --help exit 0 and list d3d12 in the --rhi target list.
  - unknown --rhi values fail nonzero on cook, package (with and without --no-cook)
    and shaderc --all, naming the expected backend list and producing no manifest,
    pak, or DDC artifacts.
  - DXC-off builds reject cook/package --rhi=d3d12 (pure and mixed with opengl)
    upfront with a d3d12 + FURY_WITH_DXC compiled-out diagnostic and no DDC output.
  - Default host cook targets include d3d12 on a DXC-on Windows build (bounded
    early-terminated cook watching for DXIL) and exclude it on DXC-off (default
    cook manifest has exactly opengl+vulkan backends).
  - Explicit mixed `cook --rhi=d3d12,opengl` produces a manifest whose backends are
    exactly {d3d12, opengl}, with 201 D3D12 permutations and exactly one
    native-conversion resource owned by d3d12 only. `package --no-cook` then writes
    a pak containing game.cookmanifest.json with unchanged backends.

Mixed cook uses a warm D3D12 cache fixture: by default it copies the already
verified DDC from test-artifacts/d3d12-cook-pipeline-test/ddc into its own isolated
DDC so only the OpenGL side compiles. If that seed is absent, the mixed cook and
package checks are skipped with a clear message while all cheap checks still run;
pass --cold-mixed to run the mixed cook cold instead.

Usage:
  python -I tests/d3d12_cook_cli.py \
      --furye-cli <dxc-on-furye-cli> --furye-cli-off <dxc-off-furye-cli> \
      [--work-dir <dir>] [--seed-ddc <dir>] [--cold-mixed]
"""

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import time

REPO = Path(__file__).resolve().parent.parent
EXAMPLES = REPO / "examples"
DEFAULT_SEED_DDC = REPO / "test-artifacts" / "d3d12-cook-pipeline-test" / "ddc"

EXPECTED_BACKENDS_LIST = "opengl,vulkan,metal,webgpu,d3d12"
D3D12_PERMUTATIONS = 201
D3D12_PERM_ROLES = {"core": 201}
# 201 .refl + 597 permutation DXIL + 1 native-conversion DXIL (d3d12_cook_pipeline.py).
D3D12_TOTAL_SHADER_ENTRIES = 799

BUILD_SCENE_LUA = """local out = arg and arg[1]
if not out or out == "" then
    io.stderr:write("expected scene output path\\n")
    error("missing scene output path")
end
local scene = Scene.Create("d3d12_cook_cli", "")
Scene.SetActive(scene)
scene:GetRenderSettings():SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
if not FileUtil.SaveFile(scene, out) then
    io.stderr:write("SaveFile failed\\n")
    error("SaveFile failed")
end
print("build_scene: saved " .. out)
"""


def clean_dir(path):
    if path.exists():
        shutil.rmtree(path)
    path.mkdir(parents=True, exist_ok=True)
    return path


def make_env(ddc_root=None):
    env = dict(os.environ)
    env.pop("FURY_SHADERC_INJECT_FAILURE", None)
    env.pop("FURY_RHI", None)
    if ddc_root is not None:
        env["FURY_DDC"] = str(ddc_root)
    return env


def run_proc(cmd, env, timeout, log_stem, cwd=EXAMPLES):
    proc = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True,
                          text=True, timeout=timeout)
    Path(str(log_stem) + ".stdout.log").write_text(proc.stdout, encoding="utf-8")
    Path(str(log_stem) + ".stderr.log").write_text(proc.stderr, encoding="utf-8")
    return proc


def tail(text, n=2000):
    return text[-n:] if text else ""


def count_files(root):
    if not root.exists():
        return 0
    return sum(1 for p in root.rglob("*") if p.is_file())


def find_dxil_files(root):
    if not root.exists():
        return []
    return [p for p in root.rglob("*.dxil") if p.is_file()]


def check_help(fury, subcommand, log_stem):
    proc = run_proc([str(fury), subcommand, "--help"], make_env(), 60, log_stem)
    assert proc.returncode == 0, "%s --help exited %d:\n%s\n%s" % (
        subcommand, proc.returncode, tail(proc.stdout), tail(proc.stderr))
    text = proc.stdout
    assert "--rhi" in text and "d3d12" in text, "%s --help missing --rhi or d3d12:\n%s" % (subcommand, text)
    windows = [text[m.end():m.end() + 240] for m in re.finditer(re.escape("--rhi"), text)]
    assert any("d3d12" in w and "opengl" in w and "vulkan" in w for w in windows), (
        "%s --help does not mention d3d12 alongside opengl/vulkan near --rhi:\n%s" % (subcommand, text))


def check_unknown_rhi(fury, subcommand, bad_target, case_dir, scene_path, space_form=False):
    case_dir = clean_dir(case_dir)
    ddc = case_dir / "ddc"
    manifest = case_dir / "out.cookmanifest.json"
    pak = case_dir / "out.pak"
    log_stem = case_dir / "run"
    rhi_args = ["--rhi", bad_target] if space_form else ["--rhi=" + bad_target]
    if subcommand == "shaderc":
        cmd = [str(fury), "shaderc", "--all"] + rhi_args
        cwd = EXAMPLES
    else:
        cmd = [str(fury), subcommand, scene_path.name] + rhi_args + [
            "--ddc", str(ddc), "--manifest", str(manifest)]
        if subcommand == "package":
            cmd += ["--output", str(pak)]
        cwd = scene_path.parent
    proc = run_proc(cmd, make_env(ddc), 60, log_stem, cwd=cwd)
    combined = proc.stdout + "\n" + proc.stderr
    assert proc.returncode != 0, "--rhi=%s must fail (exit 0):\n%s" % (bad_target, tail(proc.stdout))
    assert "bogus" in proc.stderr and "unknown" in proc.stderr.lower(), (
        "--rhi=%s stderr does not name unknown backend:\n%s" % (bad_target, tail(proc.stderr)))
    assert EXPECTED_BACKENDS_LIST in proc.stderr, (
        "--rhi=%s stderr missing expected list %s:\n%s" % (bad_target, EXPECTED_BACKENDS_LIST, tail(proc.stderr)))
    if subcommand != "shaderc":
        assert not manifest.exists(), "unknown --rhi wrote manifest: %s" % manifest
        assert not pak.exists(), "unknown --rhi wrote pak: %s" % pak
        assert count_files(ddc) == 0, "unknown --rhi wrote DDC artifacts in %s" % ddc
        assert "cook done:" not in combined, "unknown --rhi ran cook to completion"


def check_compiled_out(fury_off, subcommand, rhi_value, extra_args, case_dir, scene_path):
    case_dir = clean_dir(case_dir)
    ddc = case_dir / "ddc"
    manifest = case_dir / "out.cookmanifest.json"
    pak = case_dir / "out.pak"
    cmd = [str(fury_off), subcommand, scene_path.name, "--rhi=" + rhi_value,
           "--ddc", str(ddc), "--manifest", str(manifest)] + extra_args
    if subcommand == "package":
        cmd += ["--output", str(pak)]
    start = time.monotonic()
    proc = run_proc(cmd, make_env(ddc), 60, case_dir / "run", cwd=scene_path.parent)
    elapsed = time.monotonic() - start
    assert proc.returncode != 0, "DXC-off %s --rhi=%s unexpectedly exited 0" % (subcommand, rhi_value)
    err = proc.stderr
    assert "d3d12" in err and "FURY_WITH_DXC" in err and re.search(r"compiled[ -]out", err), (
        "DXC-off %s --rhi=%s stderr lacks compiled-out d3d12 / FURY_WITH_DXC diagnostic:\n%s" % (
            subcommand, rhi_value, tail(err)))
    assert "unknown --rhi backend" not in err, (
        "d3d12 must be a known --rhi value even when DXC is compiled out:\n" + tail(err))
    assert not manifest.exists() and not pak.exists(), "compiled-out rejection wrote manifest or pak"
    assert find_dxil_files(ddc) == [] and count_files(ddc) == 0, (
        "compiled-out rejection must not compile/cache shaders, found files in %s" % ddc)
    return {"reject_seconds": round(elapsed, 3)}


def terminate_process(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=15)


def run_bounded_cook(fury, scene_path, ddc, manifest_path, seconds, stop_when_dxil):
    ddc.mkdir(parents=True, exist_ok=True)
    stdout_path = ddc.parent / "bounded.stdout.log"
    stderr_path = ddc.parent / "bounded.stderr.log"
    cmd = [str(fury), "cook", str(scene_path), "--ddc", str(ddc), "--manifest", str(manifest_path)]
    deadline = time.monotonic() + seconds
    exited_early = False
    natural_rc = None
    with open(stdout_path, "wb") as out_fh, open(stderr_path, "wb") as err_fh:
        proc = subprocess.Popen(cmd, cwd=EXAMPLES, env=make_env(ddc), stdout=out_fh, stderr=err_fh)
        try:
            while time.monotonic() < deadline:
                if stop_when_dxil and find_dxil_files(ddc):
                    break
                if proc.poll() is not None:
                    exited_early = True
                    natural_rc = proc.returncode
                    break
                time.sleep(1.0)
        finally:
            terminate_process(proc)
    stdout = stdout_path.read_text(encoding="utf-8", errors="replace")
    stderr = stderr_path.read_text(encoding="utf-8", errors="replace")
    return exited_early, natural_rc, stdout, stderr


def read_pak_index(pak_path):
    """Parse FURYPAK1 index using only stdlib; returns (boot_key, entries dict)."""
    data = pak_path.read_bytes()
    footer_size = 8 + 4 + 8 + 8 + 20 + 4
    assert len(data) >= footer_size, "pak smaller than FURYPAK1 footer"
    footer = data[-footer_size:]
    assert footer[:8] == b"FURYPAK1", "bad pak magic: %r" % footer[:8]
    version, index_offset, index_size = struct.unpack("<IQQ", footer[8:28])
    expected_sha1 = footer[28:48]
    assert version >= 1, "unsupported pak version %d" % version
    index = data[index_offset:index_offset + index_size]
    assert hashlib.sha1(index).digest() == expected_sha1, "pak index SHA-1 mismatch"

    pos = 0

    def take(fmt):
        nonlocal pos
        values = struct.unpack_from(fmt, index, pos)
        pos += struct.calcsize(fmt)
        return values

    entry_count, = take("<I")
    entries = {}
    for _ in range(entry_count):
        key_len, = take("<I")
        key = index[pos:pos + key_len].decode("utf-8")
        pos += key_len
        data_offset, uncompressed_size, codec, block_size, block_count = take("<QQIII")
        block_sizes = take("<%dI" % block_count) if block_count else ()
        if version >= 2:
            pos += 20 * block_count
        entry_sha1 = index[pos:pos + 20]
        pos += 20
        entries[key] = {
            "data_offset": data_offset, "size": uncompressed_size, "codec": codec,
            "block_size": block_size, "block_count": block_count, "sha1": entry_sha1,
        }
    boot_len, = take("<I")
    boot_key = index[pos:pos + boot_len].decode("utf-8")
    return boot_key, entries, data


def read_raw_pak_entry(data, entry):
    assert entry["codec"] == 0 and entry["block_count"] == 0, "expected uncompressed pak entry"
    start = entry["data_offset"]
    payload = data[start:start + entry["size"]]
    assert hashlib.sha1(payload).digest() == entry["sha1"], "pak entry SHA-1 mismatch"
    return payload


def check_manifest_backends(manifest):
    assert manifest.get("unresolved") == [], "unresolved assets: %r" % manifest.get("unresolved")
    entries = manifest.get("shaders")
    assert isinstance(entries, list) and entries, "manifest has no shaders entries"
    shader_backends = Counter(e.get("backend") for e in entries)
    assert set(shader_backends) == {"d3d12", "opengl"}, (
        "mixed cook manifest backends must be exactly d3d12 and opengl, got %r" % dict(shader_backends))

    for section, items in manifest.items():
        if isinstance(items, list):
            for item in items:
                if isinstance(item, dict) and "backend" in item:
                    assert item["backend"] in ("d3d12", "opengl"), (
                        "unexpected backend %r in manifest.%s" % (item["backend"], section))

    d3d12 = [e for e in entries if e["backend"] == "d3d12"]
    opengl = [e for e in entries if e["backend"] == "opengl"]
    conv_all = [e for e in entries if e.get("role") == "native-conversion" or e.get("shader") == "D3D12IndirectConversion"]
    assert all(e["backend"] == "d3d12" for e in conv_all), "native-conversion entry owned by non-d3d12 backend"
    conv = [e for e in d3d12 if e.get("role") == "native-conversion"]
    assert len(conv) == 1 and len(conv_all) == 1, "expected exactly one native-conversion entry: %r" % conv_all
    assert conv[0].get("shader") == "D3D12IndirectConversion" and conv[0].get("permutation") == "version=1", conv
    assert conv[0].get("profile") == "cs_6_0" and conv[0].get("artifact_role") == "primary", conv
    assert conv[0].get("ddc", "").endswith(".comp.dxil"), conv

    non_conv_d3d12 = [e for e in d3d12 if e.get("role") != "native-conversion"]
    perm_roles = {}
    for e in non_conv_d3d12:
        key = (e["shader"], e["permutation"])
        if key in perm_roles:
            assert perm_roles[key] == e.get("role"), "inconsistent role for %r" % (key,)
        perm_roles[key] = e.get("role")
    assert len(perm_roles) == D3D12_PERMUTATIONS, (
        "expected %d distinct d3d12 permutations, got %d" % (D3D12_PERMUTATIONS, len(perm_roles)))
    roles = Counter(perm_roles.values())
    assert dict(roles) == D3D12_PERM_ROLES, "d3d12 permutation roles %r != %r" % (dict(roles), D3D12_PERM_ROLES)
    assert len(d3d12) == D3D12_TOTAL_SHADER_ENTRIES, (
        "expected %d d3d12 shader entries, got %d" % (D3D12_TOTAL_SHADER_ENTRIES, len(d3d12)))
    assert len(opengl) > 0, "mixed cook produced no opengl shader entries"
    return {
        "d3d12_entries": len(d3d12),
        "d3d12_permutations": len(perm_roles),
        "d3d12_native_conversion": len(conv),
        "opengl_entries": len(opengl),
        "backends": sorted(shader_backends),
    }


def build_fixture(fury, fixture_dir):
    fixture_dir = clean_dir(fixture_dir)
    lua_path = fixture_dir / "build_scene.lua"
    scene_path = fixture_dir / "scene.json"
    ddc = fixture_dir / "ddc"
    lua_path.write_text(BUILD_SCENE_LUA, encoding="utf-8", newline="\n")
    proc = run_proc([str(fury), "exec-script", str(lua_path), str(scene_path)],
                    make_env(ddc), 300, fixture_dir / "build_scene")
    assert proc.returncode == 0 and scene_path.is_file(), (
        "fixture scene creation failed (exit %d):\n%s\n%s" % (proc.returncode, tail(proc.stdout), tail(proc.stderr)))
    return scene_path


class SkipCheck(Exception):
    pass


def run_all_checks(args):
    fury_on = args.furye_cli.resolve()
    fury_off = args.furye_cli_off.resolve()
    for label, p in (("furye-cli", fury_on), ("furye-cli-off", fury_off)):
        if not p.is_file():
            raise SystemExit("%s not found at %s" % (label, p))

    work_dir = args.work_dir.resolve()
    work_dir.mkdir(parents=True, exist_ok=True)
    scene_path = build_fixture(fury_on, work_dir / "fixture")
    results = {}

    def record(name, fn):
        start = time.monotonic()
        try:
            info = fn()
            entry = {"status": "pass", "seconds": round(time.monotonic() - start, 2)}
            if info is not None:
                entry["info"] = info
            results[name] = entry
            print("PASS %s (%.2fs)%s" % (name, entry["seconds"],
                                        " " + json.dumps(info) if info is not None else ""), flush=True)
        except SkipCheck as exc:
            results[name] = {"status": "skip", "reason": str(exc)}
            print("SKIP %s: %s" % (name, exc), flush=True)
        except AssertionError as exc:
            results[name] = {"status": "fail", "seconds": round(time.monotonic() - start, 2), "error": str(exc)}
            print("FAIL %s: %s" % (name, str(exc)[:1500]), flush=True)
        except subprocess.TimeoutExpired as exc:
            results[name] = {"status": "fail", "seconds": round(time.monotonic() - start, 2),
                             "error": "timeout after %ss: %s" % (exc.timeout, exc.cmd)}
            print("FAIL %s: timeout" % name, flush=True)

    for tag, binary in (("dxc_on", fury_on), ("dxc_off", fury_off)):
        for sub in ("cook", "package", "shaderc"):
            record("help_%s_%s" % (sub, tag),
                   lambda b=binary, s=sub: check_help(b, s, work_dir / ("help_%s_%s" % (s, tag))))

    unknown_cases = [
        ("cook_eq", "cook", "bogus", False),
        ("cook_mixed_space", "cook", "d3d12,bogus", True),
        ("package_eq", "package", "bogus", False),
        ("package_mixed_space", "package", "d3d12,bogus", True),
        ("shaderc_eq", "shaderc", "bogus", False),
        ("shaderc_mixed_space", "shaderc", "d3d12,bogus", True),
    ]
    for label, sub, bad, space_form in unknown_cases:
        case_dir = work_dir / "unknown" / label
        record("unknown_rhi_" + label, lambda s=sub, b=bad, sf=space_form, d=case_dir:
               check_unknown_rhi(fury_on, s, b, d, scene_path, space_form=sf))

    # Package --no-cook must also reject unknown --rhi before touching the pak.
    def package_no_cook_unknown():
        case_dir = clean_dir(work_dir / "unknown" / "package_no_cook")
        ddc = case_dir / "ddc"
        manifest = case_dir / "preexisting.cookmanifest.json"
        pak = case_dir / "out.pak"
        manifest.write_text(json.dumps({"target": "legacy", "textures": [], "shaders": [],
                                        "passthrough": [], "unresolved": []}), encoding="utf-8")
        proc = run_proc([str(fury_on), "package", scene_path.name, "--no-cook",
                         "--rhi=bogus", "--ddc", str(ddc), "--manifest", str(manifest),
                         "--output", str(pak)], make_env(ddc), 60, case_dir / "run",
                        cwd=scene_path.parent)
        assert proc.returncode != 0, "package --no-cook --rhi=bogus exited 0"
        assert "bogus" in proc.stderr and EXPECTED_BACKENDS_LIST in proc.stderr, tail(proc.stderr)
        assert not pak.exists(), "package --no-cook --rhi=bogus wrote a pak"
    record("unknown_rhi_package_no_cook", package_no_cook_unknown)

    record("compiled_out_cook_d3d12", lambda: check_compiled_out(
        fury_off, "cook", "d3d12", [], work_dir / "compiled-out" / "cook_pure", scene_path))
    record("compiled_out_cook_mixed_opengl_d3d12", lambda: check_compiled_out(
        fury_off, "cook", "opengl,d3d12", [], work_dir / "compiled-out" / "cook_mixed", scene_path))
    record("compiled_out_package_d3d12", lambda: check_compiled_out(
        fury_off, "package", "d3d12", [], work_dir / "compiled-out" / "package_pure", scene_path))

    def package_off_no_cook():
        case_dir = clean_dir(work_dir / "compiled-out" / "package_no_cook")
        ddc = case_dir / "ddc"
        manifest = case_dir / "preexisting.cookmanifest.json"
        pak = case_dir / "out.pak"
        manifest.write_text(json.dumps({"target": "legacy", "textures": [], "shaders": [],
                                        "passthrough": [], "unresolved": []}), encoding="utf-8")
        proc = run_proc([str(fury_off), "package", scene_path.name, "--no-cook",
                         "--rhi=d3d12", "--ddc", str(ddc), "--manifest", str(manifest),
                         "--output", str(pak)], make_env(ddc), 60, case_dir / "run",
                        cwd=scene_path.parent)
        assert proc.returncode != 0, "DXC-off package --no-cook --rhi=d3d12 exited 0"
        assert "d3d12" in proc.stderr and "FURY_WITH_DXC" in proc.stderr, tail(proc.stderr)
        assert not pak.exists(), "compiled-out package --no-cook wrote a pak"
    record("compiled_out_package_no_cook_d3d12", package_off_no_cook)

    def default_on_probe():
        d = work_dir / "defaults" / "on"
        if d.exists():
            shutil.rmtree(d)
        d.mkdir(parents=True)
        exited_early, rc, out, err = run_bounded_cook(
            fury_on, scene_path, d / "ddc", d / "m.json", 120, True)
        dxil = find_dxil_files(d / "ddc")
        manifest_file = d / "m.json"
        if not dxil and exited_early and rc == 0 and manifest_file.is_file():
            doc = json.loads(manifest_file.read_text(encoding="utf-8"))
            assert any(e.get("backend") == "d3d12" for e in doc.get("shaders", [])), (
                "default cook finished without d3d12 in manifest: %r" % doc.get("shaders", [])[:2])
            return {"completed": True, "backends": sorted({e["backend"] for e in doc["shaders"]})}
        assert dxil, "default cook (no --rhi) produced no .dxil files in 120s (early_exit=%s rc=%s):\n%s\n%s" % (
            exited_early, rc, tail(out), tail(err))
        return {"dxil_observed": len(dxil), "terminated_early": not exited_early}
    record("default_host_targets_dxc_on", default_on_probe)

    def default_off_probe():
        # Full default DXC-off cook compiles only opengl+vulkan (~1 min, no DXC),
        # giving an exact manifest backend set instead of a timing heuristic.
        d = work_dir / "defaults" / "off"
        if d.exists():
            shutil.rmtree(d)
        d.mkdir(parents=True)
        ddc = d / "ddc"
        manifest_file = d / "scene.cookmanifest.json"
        proc = run_proc([str(fury_off), "cook", str(scene_path), "--ddc", str(ddc),
                         "--manifest", str(manifest_file)], make_env(ddc), 600,
                        d / "default_cook")
        assert proc.returncode == 0 and manifest_file.is_file(), (
            "DXC-off default cook failed rc=%d:\n%s\n%s" % (proc.returncode, tail(proc.stdout), tail(proc.stderr)))
        doc = json.loads(manifest_file.read_text(encoding="utf-8"))
        backends = sorted({e["backend"] for e in doc.get("shaders", [])})
        assert backends == ["opengl", "vulkan"], "DXC-off default cook backends %r != opengl+vulkan" % backends
        assert find_dxil_files(ddc) == [], "DXC-off default cook produced DXIL files"
        return {"backends": backends}
    record("default_host_targets_dxc_off", default_off_probe)

    def mixed_cook_and_package():
        mixed_dir = clean_dir(work_dir / "mixed")
        ddc = mixed_dir / "ddc"
        seed = args.seed_ddc.resolve() if args.seed_ddc else None
        if seed is not None and seed.is_dir() and find_dxil_files(seed):
            print("Seeding isolated mixed DDC from warm D3D12 cache fixture: %s" % seed, flush=True)
            shutil.copytree(str(seed), str(ddc))
            mode = "warm-seed:" + str(seed)
        elif not args.cold_mixed:
            raise SkipCheck("no warm D3D12 DDC seed at %s; skipped only the mixed cook/package compile "
                            "(pass --cold-mixed to compile from cold DDC)" % seed)
        else:
            print("No warm seed used; running cold mixed cook (may take several minutes)", flush=True)
            mode = "cold"
            ddc.mkdir(parents=True, exist_ok=True)

        manifest_path = mixed_dir / "scene.cookmanifest.json"
        cook_proc = run_proc([str(fury_on), "cook", str(scene_path), "--rhi=d3d12,opengl",
                              "--ddc", str(ddc), "--manifest", str(manifest_path)],
                             make_env(ddc), 1800, mixed_dir / "cook")
        assert cook_proc.returncode == 0 and manifest_path.is_file(), (
            "mixed cook --rhi=d3d12,opengl failed (exit %d, mode=%s):\n%s\n%s" % (
                cook_proc.returncode, mode, tail(cook_proc.stdout, 3000), tail(cook_proc.stderr, 3000)))
        manifest_bytes = manifest_path.read_bytes()
        manifest = json.loads(manifest_bytes.decode("utf-8"))
        info = check_manifest_backends(manifest)

        # package keys the scene under cwd, and resolves passthrough sources from cwd;
        # stage a self-contained project dir inside our work dir for it.
        project_dir = clean_dir(mixed_dir / "project")
        shutil.copy2(str(scene_path), str(project_dir / "scene.json"))
        for entry in manifest.get("passthrough", []):
            rel = entry.get("source", "")
            if not rel or Path(rel).is_absolute():
                continue
            src = EXAMPLES / rel
            dst = project_dir / rel
            assert src.is_file(), "passthrough source missing from examples: %s" % src
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(str(src), str(dst))

        pak_path = mixed_dir / "scene.pak"
        pkg_proc = run_proc([str(fury_on), "package", "scene.json", "--no-cook",
                             "--rhi=d3d12,opengl", "--ddc", str(ddc), "--manifest", str(manifest_path),
                             "--output", str(pak_path), "--compression", "none"],
                            make_env(ddc), 600, mixed_dir / "package", cwd=project_dir)
        assert pkg_proc.returncode == 0 and pak_path.is_file() and pak_path.stat().st_size > 0, (
            "package --no-cook failed (exit %d):\n%s\n%s" % (pkg_proc.returncode, tail(pkg_proc.stdout), tail(pkg_proc.stderr)))
        assert manifest_path.read_bytes() == manifest_bytes, "package modified the cook manifest on disk"

        boot_key, pak_entries, pak_data = read_pak_index(pak_path)
        assert boot_key in pak_entries and boot_key.endswith(".json"), "bad pak boot key: %r" % boot_key
        for e in manifest["shaders"]:
            assert e["key"] in pak_entries, "shader pak key missing from pak index: %s" % e["key"]
        assert "game.cookmanifest.json" in pak_entries, "pak missing game.cookmanifest.json"
        embedded = json.loads(read_raw_pak_entry(pak_data, pak_entries["game.cookmanifest.json"]).decode("utf-8"))
        assert embedded == manifest, "pak game.cookmanifest.json differs from on-disk manifest"
        assert set(Counter(e["backend"] for e in embedded["shaders"])) == {"d3d12", "opengl"}
        info["mode"] = mode
        info["pak_entries"] = len(pak_entries)
        info["pak_bytes"] = pak_path.stat().st_size
        return info

    record("mixed_cook_and_package", mixed_cook_and_package)

    summary_path = work_dir / "summary.json"
    summary_path.write_text(json.dumps(results, indent=2), encoding="utf-8")
    failed = [k for k, v in results.items() if v["status"] == "fail"]
    skipped = [k for k, v in results.items() if v["status"] == "skip"]
    print("\nSummary: %d passed, %d failed, %d skipped (details: %s)" % (
        sum(1 for v in results.values() if v["status"] == "pass"), len(failed), len(skipped), summary_path))
    if failed:
        print("Failed checks: " + ", ".join(failed))
    if skipped:
        print("Skipped checks: " + ", ".join(skipped))
    return 1 if failed else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--furye-cli", type=Path, required=True, help="Path to DXC-enabled furye-cli")
    ap.add_argument("--furye-cli-off", type=Path, required=True, help="Path to DXC-disabled furye-cli")
    ap.add_argument("--work-dir", type=Path, default=REPO / "test-artifacts" / "d3d12-cook-cli-test",
                    help="Isolated work dir for fixture, manifests, DDCs, pak and logs")
    ap.add_argument("--seed-ddc", type=Path, default=DEFAULT_SEED_DDC,
                    help="Optional warm D3D12 DDC directory copied into the isolated mixed DDC")
    ap.add_argument("--cold-mixed", action="store_true",
                    help="Run the mixed cook cold when the warm seed DDC is absent")
    args = ap.parse_args()
    return run_all_checks(args)


if __name__ == "__main__":
    sys.exit(main())
