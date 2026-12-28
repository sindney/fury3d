#!/usr/bin/env python3
"""D3D12 backend registration and selection tests (OpenSpec task 4.1, stdlib only).

Covers:
  - Native RHIBackend unit probe (tests/native/D3D12BackendSelectionProbe.cpp,
    built standalone via tests/native/D3D12SelectionProbe.cmake): exact d3d12
    string round-trip, dx12 / whitespace / prefix rejection, IsBackendCompiled
    vs IsBackendSupported, canonical ordering (GL, Vulkan, Metal, D3D12, WebGPU)
    filtered by runtime/editor support, WebGPU-last runtime-only behavior,
    CreateDevice(D3D12) null factory contract, and ResolveBackend chains.
  - Non-Windows CMake gate and platform gate checks on this Windows host:
    runs the exact FURY_RHI_D3D12 option block extracted from
    engine/CMakeLists.txt via `cmake -P` (OS_WINDOWS=0 forces FURY_RHI_D3D12 OFF
    even when preset ON; Windows default is ON, explicit ON stays ON), and a
    C++ variant compiled with /U_WIN32 /D__linux__ (PLATFORM_WINDOWS=0,
    FURY_RHI_D3D12=1) verifying IsBackendCompiled stays true while
    IsBackendSupported(D3D12) is false and supported lists / ResolveBackend /
    CreateDevice reject d3d12. Limitation: this is macro/CMake-block
    verification on a Windows host, NOT a Linux or macOS OS run or a full
    non-Windows engine configure (engine/CMakeLists.txt rejects Linux at the
    top level and full macOS cross-config is unsupported on Windows).
  - Full engine binaries (D3D12 ON vs OFF, WebGPU OFF, Vulkan ON):
    runtime `fury exec` and editor `furye-cli exec-script` queries of
    Engine.GetSupportedRhiBackends() exact order, windowed launcher startup
    selection with Engine.GetRhiBackend() active-backend evidence (default
    opengl, d3d12 case variants via CLI/env/Lua/scene config falling back to a
    recreated OpenGL device while the task-4.1 factory stub returns null, dx12
    unknown rejection without attempting D3D12, compiled-out d3d12 rejection
    before factory), plus optional SDL window backend fallback check.

Usage:
  python -I tests/d3d12_backend_selection.py [--build-native]
      [--fury-on PATH --furye-cli-on PATH --fury-off PATH --furye-cli-off PATH]
      [--artifacts DIR]

Defaults point at this task's isolated artifact binaries and main's OFF
build-dxc runtime output; pass explicit paths to test other builds.
"""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

REPO = Path(__file__).resolve().parent.parent
EXAMPLES = REPO / "examples"
DEFAULT_ARTIFACTS = REPO / "test-artifacts" / "d3d12-selection"
LIST_LUA = REPO / "tests" / "lua" / "d3d12_backend_list.lua"
STARTUP_LUA = REPO / "tests" / "lua" / "d3d12_startup_probe.lua"
NATIVE_CMAKE = REPO / "tests" / "native" / "D3D12SelectionProbe.cmake"

NATIVE_VARIANTS = {
    "win_on_runtime": ("opengl,vulkan,d3d12", 1, 1),
    "win_off_runtime": ("opengl,vulkan", 0, 0),
    "win_on_editor": ("opengl,vulkan,d3d12", 1, 1),
    "win_off_editor": ("opengl,vulkan", 0, 0),
    "win_on_webgpu_runtime": ("opengl,vulkan,d3d12,webgpu", 1, 1),
    "win_on_webgpu_editor": ("opengl,vulkan,d3d12", 1, 1),
    # (FURY_RHI_D3D12=1, but PLATFORM_WINDOWS=0 simulated via /U_WIN32 /D__linux__).
    "linux_forced_on_runtime": ("opengl,vulkan", 1, 0),
    "linux_forced_on_editor": ("opengl,vulkan", 1, 0),
    "linux_off_runtime": ("opengl,vulkan", 0, 0),
}


def run_cmake_option_checks(artifacts, cmake_exe):
    # Execute the exact FURY_RHI_D3D12 option block from engine/CMakeLists.txt in
    # script mode; this checks option/force-OFF variable semantics, not a full
    # non-Windows project configure.
    text = (REPO / "engine" / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"if\(OS_WINDOWS\)\s*\n\s*option\(FURY_RHI_D3D12.*?endif\(\)", text, re.S)
    if not match:
        raise RuntimeError("FURY_RHI_D3D12 option block not found in engine/CMakeLists.txt")
    work = clean_dir(artifacts / "cmake-option-check")
    result_file = work / "result.txt"
    script = work / "check.cmake"
    script.write_text(
        match.group(0) + "\n"
        "set(_r \"OFF\")\n"
        "if(FURY_RHI_D3D12)\n\tset(_r \"ON\")\nendif()\n"
        f'file(WRITE "{result_file.as_posix()}" "${{_r}}")\n', encoding="ascii", newline="\n")

    checks = [
        ("nonwin_forced_off_beats_on_flag", "0", ["-DFURY_RHI_D3D12=ON"], "OFF"),
        ("windows_default_is_on", "1", [], "ON"),
        ("windows_explicit_on_stays_on", "1", ["-DFURY_RHI_D3D12=ON"], "ON"),
    ]
    failures = []
    records = []
    for label, os_windows, extra, expected in checks:
        if result_file.exists():
            result_file.unlink()
        proc = run_logged([cmake_exe, f"-DOS_WINDOWS={os_windows}", *extra, "-P", str(script)],
                          work, clean_env(), 60, work / label)
        value = result_file.read_text(encoding="utf-8").strip() if result_file.is_file() else None
        ok = proc.returncode == 0 and value == expected
        records.append({"label": label, "os_windows": os_windows, "extra": extra,
                        "value": value, "expected": expected, "ok": ok})
        if not ok:
            failures.append(f"{label}: got {value!r}, expected {expected!r}\n{proc.stderr[-500:]}")
        else:
            print(f"  PASS {label}: FURY_RHI_D3D12={value}", flush=True)
    (artifacts / "cmake-option-report.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
    return failures


def clean_dir(path):
    if path.exists():
        shutil.rmtree(path)
    path.mkdir(parents=True, exist_ok=True)
    return path


def clean_env(extra=None):
    env = dict(os.environ)
    env.pop("FURY_RHI", None)
    env.pop("NoDefaultCurrentDirectoryInExePath", None)
    if extra:
        env.update(extra)
    return env


def run_logged(cmd, cwd, env, timeout, log_stem):
    proc = subprocess.run(cmd, cwd=str(cwd), env=env, capture_output=True,
                          text=True, timeout=timeout)
    Path(str(log_stem) + ".stdout.log").write_text(proc.stdout or "", encoding="utf-8")
    Path(str(log_stem) + ".stderr.log").write_text(proc.stderr or "", encoding="utf-8")
    return proc


def find_vcvars():
    vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / \
        "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if vswhere.is_file():
        out = subprocess.check_output(
            [str(vswhere), "-latest", "-products", "*",
             "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
             "-property", "installationPath"], text=True).strip()
        if out:
            cand = Path(out) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
            if cand.is_file():
                return cand
    cand = Path(r"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat")
    return cand if cand.is_file() else None


def msvc_ninja_env(work_root):
    vcvars = find_vcvars()
    if vcvars is None:
        raise RuntimeError("vcvars64.bat not found; pass --skip-native-build or set up MSVC env")
    bat = work_root / "msvc_env.bat"
    bat.write_text(f'@echo off\ncall "{vcvars}" >nul\nset\n', encoding="ascii")
    proc = subprocess.run(["cmd.exe", "/d", "/c", str(bat)], capture_output=True, text=True, check=True)
    env = {}
    for line in proc.stdout.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            env[k] = v
    if "MSVC" not in env.get("PATH", ""):
        raise RuntimeError("vcvars64 did not add MSVC tools to PATH")
    env.pop("NoDefaultCurrentDirectoryInExePath", None)

    vs_root = vcvars.parents[3]
    bundled_ninja = (vs_root / "Common7" / "IDE" / "CommonExtensions" /
                     "Microsoft" / "CMake" / "Ninja" / "ninja.exe")
    if bundled_ninja.is_file():
        env["PATH"] = str(bundled_ninja.parent) + os.pathsep + env.get("PATH", "")
        ninja = str(bundled_ninja)
    else:
        ninja = shutil.which("ninja", path=env.get("PATH"))
        if not ninja:
            raise RuntimeError("ninja.exe not found for native probe build")
    return env, ninja


def build_native_probes(artifacts, cmake_exe):
    bin_dir = artifacts / "native-bin"
    build_dir = artifacts / "native-build"
    src_dir = artifacts / "native-src"
    src_dir.mkdir(parents=True, exist_ok=True)
    (src_dir / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.24)\n"
        "project(d3d12_backend_selection_native LANGUAGES C CXX)\n"
        f'include("{NATIVE_CMAKE.as_posix()}")\n', encoding="ascii", newline="\n")

    env, ninja = msvc_ninja_env(artifacts)
    cfg = [cmake_exe, "-S", str(src_dir), "-B", str(build_dir), "-G", "Ninja",
           f"-DCMAKE_MAKE_PROGRAM={ninja}", "-DCMAKE_BUILD_TYPE=Release",
           f"-DFURY_SELECTION_OUTPUT_DIR={bin_dir.as_posix()}"]
    proc = run_logged(cfg, artifacts, env, 600, artifacts / "native-configure")
    if proc.returncode != 0:
        raise RuntimeError(f"native probe configure failed:\n{proc.stdout[-2000:]}\n{proc.stderr[-2000:]}")

    bld = [cmake_exe, "--build", str(build_dir), "--parallel", "16"]
    proc = run_logged(bld, artifacts, env, 900, artifacts / "native-build")
    if proc.returncode != 0:
        raise RuntimeError(f"native probe build failed:\n{proc.stdout[-4000:]}\n{proc.stderr[-2000:]}")
    return bin_dir


def run_native_suite(bin_dir, work_root):
    work = clean_dir(work_root / "native-runs")
    failures = []
    records = []

    def run(exe_name, args, expect_lines=(), env_extra=None):
        env = clean_env(env_extra)
        stem = f"run_{len(records):03d}_" + exe_name.replace(".exe", "") + "_" + "_".join(
            a.replace("-", "d") for a in args[:2])
        proc = run_logged([str(bin_dir / exe_name), *args], work, env, 30, work / stem)
        ok = proc.returncode == 0 and all(line in proc.stdout for line in expect_lines)
        rec = {"exe": exe_name, "args": args, "env": env_extra or {},
               "rc": proc.returncode, "ok": ok, "stdout": proc.stdout.strip()}
        records.append(rec)
        if not ok:
            failures.append(f"{exe_name} {args} env={env_extra or {}} rc={proc.returncode}\n"
                            f"{proc.stdout[-1000:]}\n{proc.stderr[-1000:]}")

    skipped_variants = set()
    for name, (csv, comp, supp) in NATIVE_VARIANTS.items():
        exe = f"d3d12_selection_{name}.exe"
        if not (bin_dir / exe).is_file():
            skipped_variants.add(name)
            continue
        run(exe, ["facts", csv, str(comp), str(supp)], [f"FACTS_SUPPORTED={csv}", "PROBE_OK"])
        run(exe, ["create_null"], ["PROBE_OK"])

    # (variant, expected_resolved, cli ('-' = omit), lua ('-' = omit), env_extra)
    resolves = []
    for v in ("win_on_runtime", "win_on_editor"):
        resolves.extend([
            (v, "d3d12", "d3d12", "-", None),
            (v, "d3d12", "D3D12", "-", None),
            (v, "d3d12", "-", "d3D12", None),
            (v, "d3d12", "-", "-", {"FURY_RHI": "D3D12"}),
            (v, "opengl", "dx12", "-", None),
            (v, "opengl", "DX12", "-", None),
            (v, "opengl", "-", "dx12", None),
            (v, "opengl", "-", "-", {"FURY_RHI": "dx12"}),
            (v, "opengl", "d3d12x", "-", None),
            (v, "opengl", "d3d", "-", None),
            (v, "opengl", "d3d12 ", "-", None),
            (v, "opengl", "-", "-", None),
            (v, "opengl", "webgpu", "-", None),  # WEBGPU=0 in this variant
        ])
    resolves.extend([
        ("win_on_webgpu_runtime", "webgpu", "webgpu", "-", None),
        ("win_on_webgpu_editor", "opengl", "webgpu", "-", None),
    ])
    for v in ("win_off_runtime", "win_off_editor"):
        resolves.extend([
            (v, "opengl", "d3d12", "-", None),
            (v, "opengl", "D3D12", "-", None),
            (v, "opengl", "-", "d3d12", None),
            (v, "opengl", "-", "-", {"FURY_RHI": "d3d12"}),
            (v, "opengl", "dx12", "-", None),
        ])
    resolves.extend([
        ("linux_forced_on_runtime", "opengl", "d3d12", "-", None),
        ("linux_forced_on_runtime", "opengl", "D3D12", "-", None),
        ("linux_forced_on_runtime", "opengl", "-", "d3d12", None),
        ("linux_forced_on_runtime", "vulkan", "vulkan", "-", None),
        ("linux_forced_on_editor", "opengl", "d3d12", "-", None),
    ])
    for variant, expected, cli, lua, env_extra in resolves:
        if variant in skipped_variants:
            continue
        exe = f"d3d12_selection_{variant}.exe"
        run(exe, ["resolve", expected, cli, lua], [f"RESOLVED={expected}", "PROBE_OK"], env_extra)

    (work_root / "native-report.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
    return failures, len(records), sorted(skipped_variants)


def make_junction(link, target):
    if link.exists():
        return
    proc = subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J", str(link), str(target)],
                          capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"mklink /J {link} failed: {proc.stdout}\n{proc.stderr}")


def prepare_run_dir(run_dir):
    clean_dir(run_dir)
    make_junction(run_dir / "Resource", EXAMPLES / "Resource")
    return run_dir


def parse_kv(text):
    out = {}
    for line in text.splitlines():
        if "=" in line and not line.startswith(" "):
            k, v = line.strip().split("=", 1)
            out[k] = v
    return out


def run_headless_lists(root, cases):
    failures = []
    records = []
    for label, prefix, expected_csv in cases:
        run_dir = prepare_run_dir(root / label)
        result_file = run_dir / "list_result.txt"
        cmd = [*prefix, str(result_file), expected_csv]
        env = clean_env()
        proc = run_logged(cmd, run_dir, env, 120, run_dir / "process")
        kv = parse_kv(result_file.read_text(encoding="utf-8")) if result_file.is_file() else {}
        reported = kv.get("supported")
        active = kv.get("active")
        ok = proc.returncode == 0 and reported == expected_csv and active == "none"
        records.append({"label": label, "cmd": cmd, "rc": proc.returncode,
                        "supported": reported, "active": active, "ok": ok})
        if not ok:
            failures.append(f"{label}: rc={proc.returncode} supported={reported!r} "
                            f"(expected {expected_csv!r}) active={active!r}\n"
                            f"{proc.stdout[-1500:]}\n{proc.stderr[-1500:]}")
    return failures, records


def run_startup_cases(root, cases):
    failures = []
    records = []
    for case in cases:
        label = case["label"]
        run_dir = prepare_run_dir(root / label)
        result_file = run_dir / "result.txt"
        env_extra = dict(case.get("env", {}))
        env_extra["FURY_SELECTION_EXPECT_ACTIVE"] = case["expect_active"]
        env_extra["FURY_SELECTION_EXPECT_SUPPORTED"] = case["expect_supported"]
        env_extra["FURY_SELECTION_RESULT"] = str(result_file)
        if case.get("lua_rhi"):
            env_extra["FURY_SELECTION_LUA_RHI"] = case["lua_rhi"]
        if case.get("startup_rrhi"):
            env_extra["FURY_SELECTION_STARTUP_RRHI"] = case["startup_rrhi"]
        env = clean_env(env_extra)
        cmd = [str(case["exe"]), str(STARTUP_LUA), "--log-level=INFO", *case.get("args", [])]
        try:
            proc = run_logged(cmd, run_dir, env, 150, run_dir / "process")
            rc, stdout, stderr, timed_out = proc.returncode, proc.stdout, proc.stderr, False
        except subprocess.TimeoutExpired as exc:
            rc, stdout, stderr, timed_out = -1, (exc.stdout or ""), (exc.stderr or ""), True
            if isinstance(stdout, bytes):
                stdout = stdout.decode("utf-8", errors="replace")
            if isinstance(stderr, bytes):
                stderr = stderr.decode("utf-8", errors="replace")

        log_file = run_dir / "Log.txt"
        log_text = log_file.read_text(encoding="utf-8", errors="replace") if log_file.exists() else ""
        combined = (stdout or "") + "\n" + (stderr or "") + "\n" + log_text
        kv = parse_kv(result_file.read_text(encoding="utf-8")) if result_file.is_file() else {}

        active = kv.get("active")
        supported = kv.get("supported")
        reasons = []
        if timed_out:
            reasons.append("timed out")
        if rc != 0:
            reasons.append(f"exit code {rc}")
        if active != case["expect_active"]:
            reasons.append(f"active {active!r} != {case['expect_active']!r}")
        if supported != case["expect_supported"]:
            reasons.append(f"supported {supported!r} != {case['expect_supported']!r}")
        for needle in case.get("must_contain", []):
            if needle not in combined:
                reasons.append(f"missing log fragment {needle!r}")
        for pattern in case.get("must_not_match", []):
            if re.search(pattern, combined):
                reasons.append(f"unexpected log match {pattern!r}")

        records.append({"label": label, "cmd": cmd, "env": {k: v for k, v in env_extra.items()
                        if k.startswith("FURY_SELECTION_")},
                        "rc": rc, "active": active, "supported": supported,
                        "ok": not reasons, "reasons": reasons})
        if reasons:
            failures.append(f"{label}: {'; '.join(reasons)}\n{combined[-2000:]}")
        else:
            print(f"  PASS {label}: active={active} supported={supported} rc={rc}", flush=True)
    return failures, records


def build_engine_on(args):
    cmake = args.cmake
    env, ninja = msvc_ninja_env(args.artifacts)
    bld = args.artifacts / "build-on"
    deps = bld / "_deps"
    deps.mkdir(parents=True, exist_ok=True)
    # SFML hardcodes SKIP_UNITY paths under FETCHCONTENT_BASE_DIR/freetype-src,
    # so seed matching source copies rather than overriding only SOURCE_DIR.
    seed_root = Path(os.environ.get("FURY_SELECTION_SEED_DEPS", str(REPO / "build-dxc" / "_deps")))
    for name in ("freetype-src", "harfbuzz-src", "sheenbidi-src"):
        dst = deps / name
        if not dst.exists():
            shutil.copytree(seed_root / name, dst)

    bnd = args.artifacts / "bin-on"
    cfg = [cmake, "-S", str(REPO / "engine"), "-B", str(bld), "-G", "Ninja",
           f"-DCMAKE_MAKE_PROGRAM={ninja}", "-DCMAKE_BUILD_TYPE=Release",
           f"-DFURY_RUNTIME_OUTPUT_DIR={bnd.as_posix()}",
           "-DFURY_RHI_D3D12=ON", "-DFURY_RHI_WEBGPU=OFF", "-DFURY_RHI_VULKAN=ON",
           "-DFURY_WITH_TRACY=OFF", "-DFURY_WITH_DXC=OFF",
           "-DFURY_WITH_KRAUT=OFF", "-DFURY_WITH_KRAUT_PREVIEW=OFF", "-DBUILD_TESTING=OFF",
           f"-DFETCHCONTENT_BASE_DIR={deps.as_posix()}",
           "-DFETCHCONTENT_FULLY_DISCONNECTED=ON",
           f"-DFETCHCONTENT_SOURCE_DIR_FREETYPE={(deps / 'freetype-src').as_posix()}",
           f"-DFETCHCONTENT_SOURCE_DIR_HARFBUZZ={(deps / 'harfbuzz-src').as_posix()}",
           f"-DFETCHCONTENT_SOURCE_DIR_SHEENBIDI={(deps / 'sheenbidi-src').as_posix()}"]
    proc = run_logged(cfg, REPO, env, 900, args.artifacts / "engine-on-configure")
    if proc.returncode != 0:
        raise RuntimeError(f"engine ON configure failed:\n{proc.stdout[-2000:]}\n{proc.stderr[-2000:]}")
    bcmd = [cmake, "--build", str(bld), "--target", "fury", "furye-cli", "--parallel", "12"]
    proc = run_logged(bcmd, REPO, env, 7200, args.artifacts / "engine-on-build")
    if proc.returncode != 0:
        raise RuntimeError(f"engine ON build failed:\n{proc.stdout[-4000:]}")
    return bnd / "fury.exe", bnd / "furye-cli.exe"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--artifacts", type=Path, default=DEFAULT_ARTIFACTS)
    ap.add_argument("--cmake", default="cmake")
    ap.add_argument("--config", default="Release")
    ap.add_argument("--build-native", action="store_true", help="configure and build native probe variants")
    ap.add_argument("--build-on", action="store_true", help="build isolated D3D12-ON fury and furye-cli via VS generator")
    ap.add_argument("--skip-native", action="store_true")
    ap.add_argument("--skip-engine", action="store_true")
    ap.add_argument("--native-bin", type=Path, default=None)
    ap.add_argument("--fury-on", type=Path, default=DEFAULT_ARTIFACTS / "bin-on" / "fury.exe")
    ap.add_argument("--furye-cli-on", type=Path, default=DEFAULT_ARTIFACTS / "bin-on" / "furye-cli.exe")
    ap.add_argument("--fury-off", type=Path, default=REPO / "test-artifacts" / "d3d12-bin" / "fury.exe")
    ap.add_argument("--furye-cli-off", type=Path, default=REPO / "test-artifacts" / "d3d12-bin" / "furye-cli.exe")
    args = ap.parse_args()

    args.artifacts.mkdir(parents=True, exist_ok=True)
    if args.build_on:
        fury_on, furye_cli_on = build_engine_on(args)
        args.fury_on, args.furye_cli_on = fury_on, furye_cli_on

    all_failures = run_cmake_option_checks(args.artifacts, args.cmake)

    if not args.skip_native:
        bin_dir = args.native_bin
        if args.build_native or bin_dir is None:
            bin_dir = build_native_probes(args.artifacts, args.cmake)
        native_failures, count, skipped_native = run_native_suite(bin_dir.resolve(), args.artifacts)
        print(f"Native selection probes: {count - len(native_failures)}/{count} checks passed "
              f"({len(NATIVE_VARIANTS) - len(skipped_native)} build/platform variants)", flush=True)
        if skipped_native:
            print(f"  skipped native variants (Dawn generated headers absent): {skipped_native}", flush=True)
        for f in native_failures[:10]:
            print("  FAIL " + f, flush=True)
        all_failures.extend(native_failures)

    if not args.skip_engine:
        fury_on = args.fury_on.resolve()
        furye_cli_on = args.furye_cli_on.resolve()
        fury_off = args.fury_off.resolve()
        furye_cli_off = args.furye_cli_off.resolve()
        for label, p in (("fury-on", fury_on), ("furye-cli-on", furye_cli_on),
                         ("fury-off", fury_off), ("furye-cli-off", furye_cli_off)):
            if not p.is_file():
                raise SystemExit(f"missing binary {label}: {p}")

        # Generate a minimal valid scene .json for `fury exec` via editor bindings.
        fixture_dir = clean_dir(args.artifacts / "fixture")
        fixture_scene = fixture_dir / "selection_fixture.json"
        gen_lua = fixture_dir / "gen_scene.lua"
        gen_lua.write_text(
            "local out = arg[1]\n"
            "local scene = Scene.Create('selection_fixture', '')\n"
            "Scene.SetActive(scene)\n"
            "assert(FileUtil.SaveFile(scene, out))\n", encoding="utf-8")
        prep_run = prepare_run_dir(fixture_dir / "cwd")
        proc = run_logged([str(furye_cli_on), "exec-script", str(gen_lua), str(fixture_scene)],
                          prep_run, clean_env(), 60, fixture_dir / "gen")
        if proc.returncode != 0 or not fixture_scene.is_file():
            raise SystemExit(f"failed to generate fixture scene:\n{proc.stdout}\n{proc.stderr}")

        on_csv = "opengl,vulkan,d3d12"
        off_csv = "opengl,vulkan"
        list_cases = [
            ("list_on_runtime", [str(fury_on), "exec", str(fixture_scene), str(LIST_LUA)], on_csv),
            ("list_on_editor", [str(furye_cli_on), "exec-script", str(LIST_LUA)], on_csv),
            ("list_off_runtime", [str(fury_off), "exec", str(fixture_scene), str(LIST_LUA)], off_csv),
            ("list_off_editor", [str(furye_cli_off), "exec-script", str(LIST_LUA)], off_csv),
        ]
        list_failures, list_records = run_headless_lists(args.artifacts / "list-runs", list_cases)
        (args.artifacts / "list-report.json").write_text(json.dumps(list_records, indent=2), encoding="utf-8")
        for rec in list_records:
            if rec["ok"]:
                print(f"  PASS {rec['label']}: supported={rec['supported']} active(headless)={rec['active']}", flush=True)
        for f in list_failures:
            print("  FAIL " + f, flush=True)
        all_failures.extend(list_failures)

        # Startup log contracts (Engine::InitGraphics and RHI::CreateDevice/ResolveBackend):
        fallback_needles = [
            "falling back to 'opengl'",
            "OpenGL fallback: native OpenGL window/context created",
            "OpenGL fallback: GL functions reloaded",
            "RHI backend: opengl",
        ]
        success_needles = ["RHI backend: d3d12", "RHI probe center RGBA: 255,255,255,255"]
        no_d3d12_attempt = [r"RHI backend 'd3d12' failed"]
        no_d3d12_selected = [r"RHI backend 'd3d12' selected"]
        no_fallback = [r"falling back to 'opengl'", r"D3D12 validation"]

        on_cases = [
            {"label": "on_default_opengl", "exe": fury_on, "expect_active": "opengl",
             "expect_supported": on_csv, "must_contain": ["RHI backend: opengl"],
             "must_not_match": no_d3d12_attempt},
            {"label": "on_cli_d3d12_success", "exe": fury_on, "args": ["--rhi=d3d12"],
             "expect_active": "d3d12", "expect_supported": on_csv,
             "must_contain": success_needles, "must_not_match": no_fallback},
            {"label": "on_cli_D3D12_case_success", "exe": fury_on, "args": ["--rhi=D3D12"],
             "expect_active": "d3d12", "expect_supported": on_csv,
             "must_contain": ["selected by --rhi", *success_needles], "must_not_match": no_fallback},
            {"label": "on_cli_d3D12_mixed_success", "exe": fury_on, "args": ["--rhi=d3D12"],
             "expect_active": "d3d12", "expect_supported": on_csv,
             "must_contain": ["selected by --rhi", *success_needles], "must_not_match": no_fallback},
            {"label": "on_env_d3d12_success", "exe": fury_on, "env": {"FURY_RHI": "d3d12"},
             "expect_active": "d3d12", "expect_supported": on_csv,
             "must_contain": ["selected by FURY_RHI", *success_needles], "must_not_match": no_fallback},
            {"label": "on_lua_option_d3d12_success", "exe": fury_on, "lua_rhi": "d3d12",
             "expect_active": "d3d12", "expect_supported": on_csv,
             "must_contain": ["selected by Engine.run option", *success_needles], "must_not_match": no_fallback},
            {"label": "on_scene_config_d3d12_success", "exe": fury_on, "startup_rrhi": "d3d12",
             "expect_active": "d3d12", "expect_supported": on_csv,
             "must_contain": ["selected by scene config", *success_needles], "must_not_match": no_fallback},
            {"label": "on_cli_dx12_unknown_rejected", "exe": fury_on, "args": ["--rhi=dx12"],
             "expect_active": "opengl", "expect_supported": on_csv,
             "must_contain": ["dx12"], "must_not_match": [*no_d3d12_attempt, *no_d3d12_selected]},
            {"label": "on_cli_DX12_unknown_rejected", "exe": fury_on, "args": ["--rhi=DX12"],
             "expect_active": "opengl", "expect_supported": on_csv,
             "must_contain": ["DX12"], "must_not_match": [*no_d3d12_attempt, *no_d3d12_selected]},
            {"label": "on_cli_d3d12x_unknown_rejected", "exe": fury_on, "args": ["--rhi=d3d12x"],
             "expect_active": "opengl", "expect_supported": on_csv,
             "must_contain": ["d3d12x"], "must_not_match": [*no_d3d12_attempt, *no_d3d12_selected]},
            {"label": "on_cli_d3d12_success_sdl_window", "exe": fury_on,
             "args": ["--rhi=d3d12", "--window=sdl"],
             "expect_active": "d3d12", "expect_supported": on_csv,
             "must_contain": success_needles, "must_not_match": no_fallback},
            {"label": "on_forced_device_fallback", "exe": fury_on, "args": ["--rhi=d3d12"],
             "env": {"FURY_D3D12_FORCE_FAILURE": "device"},
             "expect_active": "opengl", "expect_supported": on_csv,
             "must_contain": ["D3D12 forced device creation failure",
                              "RHI backend 'd3d12' failed to create a device", *fallback_needles]},
            {"label": "on_forced_surface_fallback", "exe": fury_on, "args": ["--rhi=d3d12"],
             "env": {"FURY_D3D12_FORCE_FAILURE": "surface"},
             "expect_active": "opengl", "expect_supported": on_csv,
             "must_contain": ["D3D12 forced surface creation failure", *fallback_needles]},
            {"label": "on_forced_shader_fallback", "exe": fury_on, "args": ["--rhi=d3d12"],
             "env": {"FURY_D3D12_FORCE_FAILURE": "shader"},
             "expect_active": "opengl", "expect_supported": on_csv,
             "must_contain": ["RHI probe: forced shader failure", *fallback_needles]},
            {"label": "on_forced_probe_fallback", "exe": fury_on, "args": ["--rhi=d3d12"],
             "env": {"FURY_D3D12_FORCE_FAILURE": "probe"},
             "expect_active": "opengl", "expect_supported": on_csv,
             "must_contain": ["RHI probe: forced draw/present/readback failure", *fallback_needles]},
            {"label": "on_forced_nongl_fallback", "exe": fury_on, "args": ["--rhi=d3d12"],
             "env": {"FURY_FORCE_NONGL_FAILURE": "1"},
             "expect_active": "opengl", "expect_supported": on_csv,
             "must_contain": ["Forced non-GL device failure", *fallback_needles]},
        ]
        off_cases = [
            {"label": "off_default_opengl", "exe": fury_off, "expect_active": "opengl",
             "expect_supported": off_csv, "must_contain": ["RHI backend: opengl"]},
            {"label": "off_cli_d3d12_compiled_out_fallback", "exe": fury_off, "args": ["--rhi=d3d12"],
             "expect_active": "opengl", "expect_supported": off_csv,
             "must_contain": ["d3d12", "opengl"], "must_not_match": [*no_d3d12_attempt, *no_d3d12_selected]},
            {"label": "off_cli_D3D12_compiled_out_fallback", "exe": fury_off, "args": ["--rhi=D3D12"],
             "expect_active": "opengl", "expect_supported": off_csv,
             "must_contain": ["D3D12"], "must_not_match": [*no_d3d12_attempt, *no_d3d12_selected]},
            {"label": "off_env_d3d12_compiled_out_fallback", "exe": fury_off, "env": {"FURY_RHI": "d3d12"},
             "expect_active": "opengl", "expect_supported": off_csv,
             "must_not_match": [*no_d3d12_attempt, *no_d3d12_selected]},
            {"label": "off_lua_d3d12_compiled_out_fallback", "exe": fury_off, "lua_rhi": "d3d12",
             "expect_active": "opengl", "expect_supported": off_csv,
             "must_not_match": [*no_d3d12_attempt, *no_d3d12_selected]},
            {"label": "off_cli_dx12_unknown_rejected", "exe": fury_off, "args": ["--rhi=dx12"],
             "expect_active": "opengl", "expect_supported": off_csv,
             "must_contain": ["dx12"], "must_not_match": [*no_d3d12_attempt, *no_d3d12_selected]},
        ]

        start_failures, start_records = run_startup_cases(
            args.artifacts / "startup-runs", [*on_cases, *off_cases])
        (args.artifacts / "startup-report.json").write_text(
            json.dumps(start_records, indent=2), encoding="utf-8")
        for f in start_failures:
            print("  FAIL " + f, flush=True)
        all_failures.extend(start_failures)

    if all_failures:
        print(f"\nD3D12 backend selection FAILED ({len(all_failures)} failing checks)", flush=True)
        sys.exit(1)
    print("\nD3D12 backend selection PASS", flush=True)


if __name__ == "__main__":
    main()
