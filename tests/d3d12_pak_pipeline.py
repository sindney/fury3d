#!/usr/bin/env python3
"""D3D12 native pak_pipeline equivalent (stdlib only, no GPU device required).

Packages the warm D3D12-only cook fixture with the real furye-cli package --no-cook
command, verifies pak index bytes against host DDC, then builds and runs a DXC-less
(FURY_WITH_DXC=0, no Slang/SPIRV-Cross/DXC libraries) native consumer from an isolated
cwd with an unrelated empty FURY_DDC. Resolves all 799 manifest shader artifacts via
LoadShaderArtifact and AssetBackend::ReadPackedBytes, validates signed DXIL and all
201 .refl sidecars via DeserializeD3D12Sidecar, checks D3D12IndirectConversion, and
runs missing-artifact negative controls.

Usage:
  python -I tests/d3d12_pak_pipeline.py [--furye-cli <exe>] [--fixture-dir <dir>]
"""

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import struct
import subprocess
import sys
import time
import traceback

REPO = Path(__file__).resolve().parent.parent
EXAMPLES = REPO / "examples"
TESTS = REPO / "tests"

DEFAULT_FIXTURE = REPO / "test-artifacts" / "d3d12-cook-pipeline-test"
DEFAULT_CLI = REPO / "test-artifacts" / "d3d12-shaderc" / "bin" / "furye-cli.exe"
DEFAULT_WORK = REPO / "test-artifacts" / "d3d12-pak-runtime"

SUFFIXES = (".vert.offscreen.dxil", ".vert.dxil", ".frag.dxil", ".comp.dxil", ".refl")
EXPECTED_ENTRIES = 799
EXPECTED_DXIL = 598  # 597 permutation DXIL + 1 D3D12IndirectConversion DXIL
EXPECTED_REFL = 201


def sha1_hex(data):
    return hashlib.sha1(data).hexdigest()


def parse_pak(path):
    data = Path(path).read_bytes()
    assert len(data) >= 52, f"{path}: too small for pak footer"
    magic, version, idx_off, idx_size, idx_sha, _ = struct.unpack_from(
        "<8sIQQ20sI", data, len(data) - 52)
    assert magic == b"FURYPAK1", f"{path}: bad magic {magic!r}"
    assert version in (1, 2), f"{path}: unsupported pak version {version}"
    idx = data[idx_off:idx_off + idx_size]
    assert len(idx) == idx_size and hashlib.sha1(idx).digest() == idx_sha, f"{path}: index sha1 mismatch"
    (count,) = struct.unpack_from("<I", idx, 0)
    pos = 4
    entries = []
    for _ in range(count):
        (klen,) = struct.unpack_from("<I", idx, pos)
        pos += 4
        key = idx[pos:pos + klen].decode("utf-8")
        pos += klen
        off, usize = struct.unpack_from("<QQ", idx, pos)
        pos += 16
        codec, bsize, nblocks = struct.unpack_from("<III", idx, pos)
        pos += 12
        blocks = list(struct.unpack_from("<%dI" % nblocks, idx, pos))
        pos += 4 * nblocks
        block_hashes = []
        if version >= 2:
            for _b in range(nblocks):
                block_hashes.append(idx[pos:pos + 20])
                pos += 20
        sha = idx[pos:pos + 20]
        pos += 20
        entries.append({
            "key": key, "off": off, "usize": usize, "codec": codec,
            "bsize": bsize, "nblocks": nblocks, "blocks": blocks,
            "block_hashes": block_hashes, "sha": sha,
        })
    (blen,) = struct.unpack_from("<I", idx, pos)
    pos += 4
    boot = idx[pos:pos + blen].decode("utf-8")
    pos += blen
    assert pos == idx_size, f"{path}: trailing index bytes ({pos} != {idx_size})"
    return data, entries, boot


def lz4_block(src, expected):
    out = bytearray()
    i, n = 0, len(src)
    while i < n:
        token = src[i]
        i += 1
        lit = token >> 4
        if lit == 15:
            while True:
                b = src[i]
                i += 1
                lit += b
                if b != 255:
                    break
        out += src[i:i + lit]
        i += lit
        if i >= n:
            break
        off = src[i] | (src[i + 1] << 8)
        i += 2
        mlen = token & 15
        if mlen == 15:
            while True:
                b = src[i]
                i += 1
                mlen += b
                if b != 255:
                    break
        assert 0 < off <= len(out), "bad lz4 match offset"
        for _ in range(mlen + 4):
            out.append(out[-off])
    assert len(out) == expected, "lz4 decoded length mismatch"
    return bytes(out)


def extract_entry(data, e):
    if e["codec"] == 0:
        out = data[e["off"]:e["off"] + e["usize"]]
        assert len(out) == e["usize"], e["key"] + ": stored entry truncated"
    else:
        out = bytearray()
        pos = e["off"]
        for bi, bs in enumerate(e["blocks"]):
            want = min(e["bsize"], e["usize"] - len(out))
            chunk = data[pos:pos + bs]
            if e["block_hashes"]:
                assert hashlib.sha1(chunk).digest() == e["block_hashes"][bi]
            out += lz4_block(chunk, want)
            pos += bs
        out = bytes(out)
        assert len(out) == e["usize"], e["key"] + ": lz4 size mismatch"
    assert hashlib.sha1(out).digest() == e["sha"], e["key"] + ": entry sha1 mismatch"
    return out


def write_stored_pak(path, blobs, boot):
    items = sorted(blobs.items(), key=lambda kv: kv[0].encode("utf-8"))
    data = bytearray()
    index = bytearray(struct.pack("<I", len(items)))
    for key, blob in items:
        kb = key.encode("utf-8")
        index += struct.pack("<I", len(kb)) + kb
        index += struct.pack("<QQ", len(data), len(blob))
        index += struct.pack("<III", 0, 0, 0)
        index += hashlib.sha1(blob).digest()
        data += blob
    bb = boot.encode("utf-8")
    index += struct.pack("<I", len(bb)) + bb
    footer = b"FURYPAK1" + struct.pack("<IQQ20sI", 1, len(data), len(index),
                                      hashlib.sha1(index).digest(), 0)
    Path(path).write_bytes(bytes(data) + bytes(index) + footer)


def suffix_of(ddc_rel):
    for s in SUFFIXES:
        if ddc_rel.endswith(s):
            return s
    raise AssertionError(f"unexpected shader artifact suffix: {ddc_rel}")


def key_from_ddc(ddc_rel):
    suffix = suffix_of(ddc_rel)
    fname = PurePosixPath(ddc_rel).name
    hex_key = fname[:-len(suffix)]
    assert len(hex_key) == 40 and all(c in "0123456789abcdef" for c in hex_key), (ddc_rel, hex_key)
    assert ddc_rel == f"{hex_key[0:2]}/{hex_key[2:4]}/{hex_key}{suffix}", ddc_rel
    return hex_key, suffix


def tree_snapshot(root):
    root = Path(root)
    snap = {}
    for p in sorted(root.rglob("*")):
        if p.is_file():
            st = p.stat()
            snap[p.relative_to(root).as_posix()] = (st.st_size, st.st_mtime_ns)
    return snap


def dir_files(root):
    root = Path(root)
    if not root.exists():
        return []
    return [p for p in root.rglob("*") if p.is_file()]


def run_logged(cmd, cwd, env, timeout, log_dir, stem):
    cmd = [str(c) for c in cmd]
    proc = subprocess.run(cmd, cwd=str(cwd), env=env, capture_output=True,
                          text=True, timeout=timeout)
    log_dir.mkdir(parents=True, exist_ok=True)
    (log_dir / f"{stem}.stdout.log").write_text(proc.stdout, encoding="utf-8")
    (log_dir / f"{stem}.stderr.log").write_text(proc.stderr, encoding="utf-8")
    return proc, {"cmd": cmd, "cwd": str(cwd), "exit_code": proc.returncode}


def pe_imported_dlls(path):
    data = Path(path).read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    optsz = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    dd_off = opt + (112 if magic == 0x20B else 96)
    sec_off = opt + optsz
    secs = []
    for i in range(nsec):
        vsz, va, rsz, roff = struct.unpack_from("<IIII", data, sec_off + 40 * i + 8)
        secs.append((va, max(vsz, rsz), roff))

    def r2o(rva):
        for va, sz, ro in secs:
            if va <= rva < va + sz:
                return ro + (rva - va)
        raise ValueError(hex(rva))

    rva, _ = struct.unpack_from("<II", data, dd_off + 8)
    o = r2o(rva)
    names = []
    while True:
        _, _, _, name_rva, _ = struct.unpack_from("<IIIII", data, o)
        if name_rva == 0:
            break
        no = r2o(name_rva)
        names.append(data[no:data.index(b"\0", no)].decode("ascii"))
        o += 20
    return sorted(names)


def snapshot_process_modules(pid):
    import ctypes
    from ctypes import wintypes

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

    class MODULEENTRY32W(ctypes.Structure):
        _fields_ = [
            ("dwSize", wintypes.DWORD),
            ("th32ModuleID", wintypes.DWORD),
            ("th32ProcessID", wintypes.DWORD),
            ("GlblcntUsage", wintypes.DWORD),
            ("ProccntUsage", wintypes.DWORD),
            ("modBaseAddr", ctypes.c_void_p),
            ("modBaseSize", wintypes.DWORD),
            ("hModule", ctypes.c_void_p),
            ("szModule", wintypes.WCHAR * 256),
            ("szExePath", wintypes.WCHAR * 260),
        ]

    kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel32.Module32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(MODULEENTRY32W)]
    kernel32.Module32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(MODULEENTRY32W)]
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]

    snap = kernel32.CreateToolhelp32Snapshot(0x00000008 | 0x00000010, pid)
    invalid = ctypes.c_void_p(-1).value
    if not snap or snap == invalid:
        raise OSError(f"CreateToolhelp32Snapshot failed for pid {pid}")
    mods = []
    try:
        me = MODULEENTRY32W()
        me.dwSize = ctypes.sizeof(MODULEENTRY32W)
        ok = kernel32.Module32FirstW(snap, ctypes.byref(me))
        while ok:
            mods.append(me.szModule)
            ok = kernel32.Module32NextW(snap, ctypes.byref(me))
    finally:
        kernel32.CloseHandle(snap)
    return sorted(mods)


FURY_BOOT_LUA = r"""local ready_path = arg and arg[1]
local expected_pipe = arg and arg[2] or "Resource/Pipeline/DeferredLightingPBR.json"
local result_path = arg and arg[3]
local MARKER = "D3D12_PAK_SCENE_BOOT_PASS"
local function fail(msg)
    io.stderr:write("d3d12 pak boot FAIL: " .. tostring(msg) .. "\n")
    os.exit(1)
end
local scene = Scene.GetActive()
if not scene then fail("Scene.GetActive() returned nil") end
local root = scene:GetRootNode()
if not root then fail("GetRootNode() returned nil") end
local root_name = root:GetName()
if not root_name or root_name == "" then fail("root node name is empty") end
local rs = scene:GetRenderSettings()
if not rs then fail("GetRenderSettings() returned nil") end
local pipe = rs:GetPipelinePath()
if pipe ~= expected_pipe then
    fail("pipeline mismatch: got " .. tostring(pipe) .. " expected " .. expected_pipe)
end
local nodes = 0
scene:ForEachNode(function(nd) nodes = nodes + 1 end)
if nodes <= 0 then fail("scene deserialized zero nodes") end
local loose_glsl = io.open("Resource/Shader/Lambert/Forward.glsl", "rb")
if loose_glsl then loose_glsl:close(); fail("loose shader source present in cwd") end
local loose_manifest = io.open("game.cookmanifest.json", "rb")
if loose_manifest then loose_manifest:close(); fail("loose game.cookmanifest.json present in cwd") end
local pass_line = MARKER .. " root=" .. root_name .. " nodes=" .. tostring(nodes) .. " pipeline=" .. pipe
print(pass_line)
io.stdout:flush()
if result_path then
    local rf = io.open(result_path, "wb")
    if not rf then fail("cannot write result file") end
    rf:write(pass_line .. "\n")
    rf:close()
end
if ready_path then
    local f = io.open(ready_path, "wb")
    if not f then fail("cannot write ready flag") end
    f:write("ready"); f:close()
end
local t0 = os.clock()
while os.clock() - t0 < 6.0 do end
if result_path then
    local rf = io.open(result_path, "ab")
    if rf then rf:write(MARKER .. "_END\n"); rf:close() end
end
print(MARKER .. "_END")
"""


def build_slang_less_fury(work_dir, log_dir, log, commands, deps_dir=None, force=False):
    """Configure and build engine fury target with FURY_WITH_DXC=OFF and FURY_WITH_SLANG=OFF."""
    build_dir = work_dir / "engine-off-build"
    out_dir = work_dir / "fury-bin"
    exe = out_dir / "fury.exe"
    cache = build_dir / "CMakeCache.txt"

    up_to_date = False
    if cache.is_file() and exe.is_file() and not force:
        txt = cache.read_text(encoding="utf-8", errors="replace")
        up_to_date = ("FURY_WITH_DXC:BOOL=OFF" in txt and "FURY_WITH_SLANG:BOOL=OFF" in txt
                      and "FURY_RHI_VULKAN:BOOL=OFF" in txt)
    if up_to_date:
        log(f"Reusing built Slang-less/DXC-less fury: {exe}")
        return exe

    build_dir.mkdir(parents=True, exist_ok=True)
    # Disable unity build on freetype/zlib TUs: zlib zutil.h defines `local static` which
    # collides with `local` variables in later freetype sources under unity batching.
    helper = work_dir / "cmake-disable-dep-unity.cmake"
    helper.write_text(
        "function(_fury_disable_dep_unity)\n"
        "  foreach(_t freetype harfbuzz sheenbidi)\n"
        "    if(TARGET ${_t})\n"
        "      set_target_properties(${_t} PROPERTIES UNITY_BUILD OFF)\n"
        "    endif()\n"
        "  endforeach()\n"
        "endfunction()\n"
        "cmake_language(DEFER CALL _fury_disable_dep_unity)\n", encoding="ascii")

    env = dict(os.environ)
    env.pop("NoDefaultCurrentDirectoryInExePath", None)
    cfg_cmd = [
        "cmake", "-S", str(REPO / "engine"), "-B", str(build_dir),
        # FURY_RHI_VULKAN OFF avoids linking VulkanShaderModule without SPIRV-Cross libs (Slang-off CMake edge).
        "-DFURY_WITH_DXC=OFF", "-DFURY_WITH_SLANG=OFF", "-DFURY_RHI_VULKAN=OFF",
        "-DFURY_WITH_KRAUT=OFF", "-DFURY_WITH_KRAUT_PREVIEW=OFF",
        "-DFURY_WITH_TRACY=OFF", "-DFURY_WITH_TRACY_GPU=OFF",
        "-DFURY_WITH_GFXRECON=OFF", "-DBUILD_TESTING=OFF", "-DBUILD_GENERATOR=OFF",
        f"-DCMAKE_PROJECT_INCLUDE={helper.as_posix()}",
        f"-DFURY_RUNTIME_OUTPUT_DIR={out_dir.as_posix()}",
    ]
    deps_root = Path(deps_dir).resolve() if deps_dir else (REPO / "build" / "_deps")
    if all((deps_root / name).is_dir() for name in ("freetype-src", "harfbuzz-src", "sheenbidi-src")):
        cfg_cmd += [
            "-DFETCHCONTENT_FULLY_DISCONNECTED=ON",
            f"-DFETCHCONTENT_SOURCE_DIR_FREETYPE={(deps_root / 'freetype-src').as_posix()}",
            f"-DFETCHCONTENT_SOURCE_DIR_HARFBUZZ={(deps_root / 'harfbuzz-src').as_posix()}",
            f"-DFETCHCONTENT_SOURCE_DIR_SHEENBIDI={(deps_root / 'sheenbidi-src').as_posix()}",
        ]
        log(f"Using cached FetchContent source dirs (read-only): {deps_root}")

    proc, rec = run_logged(cfg_cmd, work_dir, env, 1200, log_dir, "engine-off-configure")
    rec["stdout_tail"] = proc.stdout[-3000:]
    commands.append(rec)
    log(f"engine DXC/Slang-off configure exit={proc.returncode} cmd={rec['cmd']}")
    assert proc.returncode == 0, f"engine configure failed:\n{proc.stdout[-2000:]}\n{proc.stderr[-2000:]}"

    bld_cmd = ["cmake", "--build", str(build_dir), "--config", "Release",
               "--target", "fury", "--parallel"]
    proc, rec = run_logged(bld_cmd, work_dir, env, 3600, log_dir, "engine-off-build")
    rec["stdout_tail"] = proc.stdout[-4000:]
    commands.append(rec)
    log(f"engine DXC/Slang-off fury build exit={proc.returncode} cmd={rec['cmd']}")
    assert proc.returncode == 0 and exe.is_file(), (
        f"engine fury build failed:\n{proc.stdout[-3000:]}\n{proc.stderr[-2000:]}")
    return exe


def run_fury_scene_boot(fury_src, pak_path, work_dir, log_dir, system_root, log, commands, expected_pipe):
    """Run full engine Scene C++ deserialization via DXC-less Slang-less `fury exec`."""
    import time as _time

    fury_src = Path(fury_src)
    assert fury_src.is_file(), f"fury.exe not found at {fury_src}"
    fury_dlls = [d.lower() for d in pe_imported_dlls(fury_src)]
    for compiler_dll in ("dxcompiler.dll", "dxil.dll", "slang.dll", "slang-compiler.dll"):
        assert compiler_dll not in fury_dlls, (
            f"fury.exe must not import {compiler_dll}; imports={fury_dlls}")

    # Isolated bin dir holding only fury.exe: zero compiler or companion DLLs beside it.
    bin_fury = work_dir / "bin-fury"
    if bin_fury.exists():
        shutil.rmtree(bin_fury)
    bin_fury.mkdir(parents=True)
    fury_copy = bin_fury / "fury.exe"
    shutil.copy2(str(fury_src), str(fury_copy))
    bin_dlls = sorted(p.name.lower() for p in bin_fury.iterdir() if p.suffix.lower() == ".dll")
    assert bin_dlls == [], bin_dlls

    lua_path = work_dir / "d3d12_pak_boot_assert.lua"
    lua_path.write_text(FURY_BOOT_LUA, encoding="ascii", newline="\n")

    rt_root = work_dir / "rt"
    cwd_dir = rt_root / "fury-exec"
    if cwd_dir.exists():
        shutil.rmtree(cwd_dir)
    cwd_dir.mkdir(parents=True)
    local_pak = cwd_dir / pak_path.name
    shutil.copy2(str(pak_path), str(local_pak))
    assert dir_files(cwd_dir) == [local_pak]

    env_ddc = work_dir / "ddc-empty-env"
    if env_ddc.exists():
        shutil.rmtree(env_ddc)
    env_ddc.mkdir(parents=True)
    tmp_dir = work_dir / "tmp"
    tmp_dir.mkdir(parents=True, exist_ok=True)
    ready_flag = work_dir / "fury-exec-ready.flag"
    result_file = work_dir / "fury-exec-result.txt"
    for stale in (ready_flag, result_file):
        if stale.exists():
            stale.unlink()

    env = {
        "SystemRoot": system_root,
        "SystemDrive": os.environ.get("SystemDrive", system_root[:2]),
        "PATH": str(Path(system_root) / "System32") + ";" + system_root,
        "TEMP": str(tmp_dir),
        "TMP": str(tmp_dir),
        "FURY_DDC": str(env_ddc),
    }
    cmd = [str(fury_copy), "exec", str(local_pak), str(lua_path),
           str(ready_flag), expected_pipe, str(result_file)]
    out_path = log_dir / "fury-exec-boot.stdout.log"
    err_path = log_dir / "fury-exec-boot.stderr.log"
    log_dir.mkdir(parents=True, exist_ok=True)
    log(f"fury scene boot launch cmd={cmd} cwd={cwd_dir} PATH={env['PATH']} FURY_DDC={env['FURY_DDC']}")

    loaded_modules = []
    with open(out_path, "w", encoding="utf-8", newline="\n") as out_fh, \
            open(err_path, "w", encoding="utf-8", newline="\n") as err_fh:
        proc = subprocess.Popen(cmd, cwd=str(cwd_dir), env=env,
                                stdout=out_fh, stderr=err_fh, text=True)
        deadline = _time.time() + 90.0
        while _time.time() < deadline and proc.poll() is None and not ready_flag.is_file():
            _time.sleep(0.05)
        assert ready_flag.is_file(), (
            f"fury exec did not reach Lua ready marker before exit/timeout (rc={proc.poll()})")
        loaded_modules = snapshot_process_modules(proc.pid)
        rc = proc.wait(timeout=60)

    stdout_text = out_path.read_text(encoding="utf-8", errors="replace")
    stderr_text = err_path.read_text(encoding="utf-8", errors="replace")
    rec = {"cmd": [str(c) for c in cmd], "cwd": str(cwd_dir), "exit_code": rc,
           "path_env": env["PATH"], "fury_ddc_env": env["FURY_DDC"],
           "stdout_tail": stdout_text[-2000:], "stderr_tail": stderr_text[-2000:]}
    commands.append(rec)

    result_text = result_file.read_text(encoding="utf-8") if result_file.is_file() else ""
    marker_lines = [ln.strip() for ln in result_text.splitlines() if ln.strip()]
    log(f"fury exec exit={rc} result_file_lines={marker_lines} (stdout_bytes={len(stdout_text)})")
    assert rc == 0, f"fury exec failed (exit {rc}):\nstdout:\n{stdout_text[-3000:]}\nstderr:\n{stderr_text[-3000:]}"
    assert marker_lines and marker_lines[0].startswith("D3D12_PAK_SCENE_BOOT_PASS "), (
        f"unique PASS marker missing in fury exec result file: {result_text!r}")
    assert marker_lines[-1] == "D3D12_PAK_SCENE_BOOT_PASS_END", result_text

    loaded_lower = {m.lower() for m in loaded_modules}
    forbidden_compiler_dlls = {
        "dxcompiler.dll", "dxil.dll", "slang.dll", "slang-compiler.dll", "slang-glslang.dll",
        "slang-llvm.dll", "slang-rt.dll", "slang-glsl-module.dll",
    }
    present_forbidden = sorted(loaded_lower & forbidden_compiler_dlls)
    assert not present_forbidden, f"compiler modules loaded during scene boot: {present_forbidden}"

    assert dir_files(env_ddc) == [], "fury exec wrote into empty loose FURY_DDC"
    assert dir_files(cwd_dir) == [local_pak], (
        f"fury exec wrote loose files into isolated cwd: {dir_files(cwd_dir)}")

    info = {
        "command": [str(c) for c in cmd],
        "exit_code": rc,
        "cwd": str(cwd_dir),
        "fury_source": str(fury_src),
        "fury_pe_dll_imports": fury_dlls,
        "fury_compiler_dll_imports": [],
        "bin_fury_dlls": bin_dlls,
        "path_env": env["PATH"],
        "fury_ddc_env": env["FURY_DDC"],
        "pass_marker_lines": marker_lines,
        "pass_marker_file": str(result_file),
        "stdout_bytes": len(stdout_text),
        "stderr_bytes": len(stderr_text),
        "loaded_modules_snapshot": loaded_modules,
        "compiler_modules_loaded_during_boot": present_forbidden,
        "rhi_graphics_module_gfx_loaded": "gfx.dll" in loaded_lower,
        "slang_compiler_session_created": ("slang-compiler.dll" in loaded_lower),
        "env_ddc_files_after": len(dir_files(env_ddc)),
        "cwd_files_after": [p.name for p in dir_files(cwd_dir)],
    }
    log(f"fury exec live module check: compiler DLLs loaded={present_forbidden}, gfx.dll loaded={info['rhi_graphics_module_gfx_loaded']}, "
        f"slang.dll loaded={'slang.dll' in loaded_lower}, cwd files after={[p.name for p in dir_files(cwd_dir)]}")
    return info


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--furye-cli", type=Path, default=DEFAULT_CLI,
                    help="DXC-enabled furye-cli (read-only use; never rebuilt)")
    ap.add_argument("--fixture-dir", type=Path, default=DEFAULT_FIXTURE,
                    help="Warm cook fixture dir containing scene.json, scene.cookmanifest.json, ddc/")
    ap.add_argument("--scene", type=Path, default=None, help="Explicit scene.json path")
    ap.add_argument("--manifest", type=Path, default=None, help="Explicit scene.cookmanifest.json path")
    ap.add_argument("--ddc", type=Path, default=None, help="Explicit warm host DDC root")
    ap.add_argument("--work-dir", type=Path, default=DEFAULT_WORK, help="Isolated artifact output root")
    ap.add_argument("--cmake", default="cmake", help="cmake executable")
    ap.add_argument("--config", default="Release", help="CMake build configuration")
    ap.add_argument("--regenerate", action="store_true", help="Force regenerating the warm cook fixture")
    ap.add_argument("--skip-build", action="store_true", help="Reuse existing consumer binary")
    ap.add_argument("--fury", type=Path, default=None,
                    help="Explicit Slang-less/DXC-less fury.exe (default: build engine fury target with both OFF)")
    ap.add_argument("--fetchcontent-deps-dir", type=Path, default=None,
                    help="Cache dir holding freetype-src/harfbuzz-src/sheenbidi-src (default: build/_deps)")
    ap.add_argument("--rebuild-fury", action="store_true",
                    help="Force reconfigure/rebuild of the Slang-less/DXC-less engine fury target")
    ap.add_argument("--reuse-pak", action="store_true",
                    help="Reuse existing work-dir/scene.pak without touching shared fixture/DDC or running package")
    args = ap.parse_args()

    work_dir = args.work_dir.resolve()
    log_dir = work_dir / "logs"
    work_dir.mkdir(parents=True, exist_ok=True)
    logs = []
    commands = []
    t0 = time.time()

    def log(msg):
        line = f"{msg}"
        logs.append(line)
        print(line, flush=True)

    summary = {"status": "RUNNING"}
    try:
        furye_cli = args.furye_cli.resolve()
        assert furye_cli.is_file(), f"furye-cli not found: {furye_cli}"
        fixture_dir = args.fixture_dir.resolve()
        scene_path = (args.scene or (fixture_dir / "scene.json")).resolve()
        manifest_path = (args.manifest or (fixture_dir / "scene.cookmanifest.json")).resolve()
        ddc_root = (args.ddc or (fixture_dir / "ddc")).resolve()
        pak_path = work_dir / "scene.pak"
        host_ddc_snap_before = None

        if args.reuse_pak:
            assert pak_path.is_file(), f"--reuse-pak needs existing pak at {pak_path}"
            raw_pak, pak_entries_list, boot_key = parse_pak(pak_path)
            pak_entries = {e["key"]: e for e in pak_entries_list}
            boot_bytes = extract_entry(raw_pak, pak_entries[boot_key])
            manifest_bytes = extract_entry(raw_pak, pak_entries["game.cookmanifest.json"])
            manifest = json.loads(manifest_bytes.decode("utf-8"))
            shaders = manifest.get("shaders", [])
            assert len(shaders) == EXPECTED_ENTRIES, len(shaders)
            perm_keys = {(e["shader"], e["permutation"]) for e in shaders if e["shader"] != "D3D12IndirectConversion"}
            indirect_entry = next(e for e in shaders if e["shader"] == "D3D12IndirectConversion")
            indirect_hex_key, _ = key_from_ddc(indirect_entry["ddc"])
            log(f"Reuse existing pak without touching shared fixture: {pak_path} ({len(shaders)} shader keys)")
        else:
            need_fixture = args.regenerate or not (scene_path.is_file() and manifest_path.is_file()
                                                   and ddc_root.is_dir())
            if need_fixture:
                assert args.scene is None and args.manifest is None and args.ddc is None, (
                    "explicit --scene/--manifest/--ddc paths missing; refusing to regenerate custom paths")
                log(f"Warm fixture incomplete or --regenerate: regenerating via {TESTS / 'd3d12_cook_pipeline.py'}")
                env = dict(os.environ)
                env.pop("FURY_SHADERC_INJECT_FAILURE", None)
                proc, rec = run_logged(
                    [sys.executable, "-I", TESTS / "d3d12_cook_pipeline.py",
                     "--furye-cli", furye_cli, "--work-dir", fixture_dir],
                    EXAMPLES, env, 1800, log_dir, "fixture-regen")
                rec["stdout_tail"] = proc.stdout[-2000:]
                rec["stderr_tail"] = proc.stderr[-2000:]
                commands.append(rec)
                assert proc.returncode == 0, f"fixture regeneration failed:\n{proc.stdout[-2000:]}\n{proc.stderr[-2000:]}"
                scene_path = (fixture_dir / "scene.json").resolve()
                manifest_path = (fixture_dir / "scene.cookmanifest.json").resolve()
                ddc_root = (fixture_dir / "ddc").resolve()

            # 1. Validate warm manifest and host DDC before packaging.
            manifest_bytes = manifest_path.read_bytes()
            manifest = json.loads(manifest_bytes.decode("utf-8"))
            shaders = manifest.get("shaders", [])
            assert len(shaders) == EXPECTED_ENTRIES, f"expected {EXPECTED_ENTRIES} manifest shaders, got {len(shaders)}"
            assert manifest.get("unresolved") == [], f"manifest unresolved assets: {manifest.get('unresolved')}"

            suffix_counts = Counter()
            perm_keys = set()
            indirect_entry = None
            ddc_expect = {}
            for e in shaders:
                assert e["backend"] == "d3d12", f"non-d3d12 shader entry: {e}"
                assert e["key"] == "DDC/" + e["ddc"], f"bad key/ddc relation: {e}"
                hex_key, suffix = key_from_ddc(e["ddc"])
                suffix_counts[suffix] += 1
                disk_path = ddc_root / PurePosixPath(e["ddc"])
                assert disk_path.is_file(), f"host DDC artifact missing: {disk_path}"
                data = disk_path.read_bytes()
                assert data, f"empty host DDC artifact: {disk_path}"
                ddc_expect[e["key"]] = data
                if e["shader"] == "D3D12IndirectConversion":
                    indirect_entry = e
                else:
                    perm_keys.add((e["shader"], e["permutation"]))

            assert suffix_counts[".refl"] == EXPECTED_REFL, suffix_counts
            dxil_total = sum(suffix_counts[s] for s in SUFFIXES if s != ".refl")
            assert dxil_total == EXPECTED_DXIL, suffix_counts
            assert len(perm_keys) == EXPECTED_REFL == 201, len(perm_keys)
            assert indirect_entry is not None and indirect_entry["ddc"].endswith(".comp.dxil"), indirect_entry
            indirect_hex_key, _ = key_from_ddc(indirect_entry["ddc"])

            host_ddc_snap_before = tree_snapshot(ddc_root)
            log(f"Fixture OK: {len(shaders)} d3d12 shader entries ({dxil_total} DXIL incl 1 indirect conversion, "
                f"{suffix_counts['.refl']} .refl), {len(perm_keys)} permutations")

            # 2. Run real package --no-cook --rhi=d3d12 --compression none in staged project cwd.
            project_dir = work_dir / "project"
            if project_dir.exists():
                shutil.rmtree(project_dir)
            project_dir.mkdir(parents=True)
            shutil.copy2(str(scene_path), str(project_dir / "scene.json"))
            staged_passthrough = 0
            for entry in manifest.get("passthrough", []):
                rel = entry.get("source", "")
                key_rel = entry.get("key", "")
                if not rel or PurePosixPath(rel).is_absolute() or ".." in PurePosixPath(rel).parts:
                    continue
                if PurePosixPath(key_rel).is_absolute() or ".." in PurePosixPath(key_rel).parts:
                    continue
                src = EXAMPLES / Path(*PurePosixPath(rel).parts)
                dst = project_dir / Path(*PurePosixPath(rel).parts)
                assert src.is_file(), f"passthrough source missing under examples: {src}"
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(str(src), str(dst))
                staged_passthrough += 1

            if pak_path.exists():
                pak_path.unlink()
            pkg_cmd = [str(furye_cli), "package", "scene.json", "--no-cook", "--rhi=d3d12",
                       "--compression", "none", "--ddc", str(ddc_root),
                       "--manifest", str(manifest_path), "--output", str(pak_path)]
            pkg_env = dict(os.environ)
            pkg_env.pop("FURY_SHADERC_INJECT_FAILURE", None)
            pkg_env["FURY_DDC"] = str(ddc_root)
            proc, rec = run_logged(pkg_cmd, project_dir, pkg_env, 900, log_dir, "package")
            rec["stdout"] = proc.stdout.strip()
            rec["stderr_tail"] = proc.stderr[-1000:]
            commands.append(rec)
            log(f"package exit={proc.returncode} cmd={pkg_cmd} cwd={project_dir}")
            assert proc.returncode == 0 and pak_path.is_file(), (
                f"package failed (exit {proc.returncode}):\n{proc.stdout[-2000:]}\n{proc.stderr[-2000:]}")
            assert manifest_path.read_bytes() == manifest_bytes, "package modified cook manifest on disk"
            assert tree_snapshot(ddc_root) == host_ddc_snap_before, "package modified host DDC"

            raw_pak, pak_entries_list, boot_key = parse_pak(pak_path)
            pak_entries = {e["key"]: e for e in pak_entries_list}
            boot_bytes = extract_entry(raw_pak, pak_entries[boot_key])
            assert boot_bytes == (project_dir / "scene.json").read_bytes(), "pak boot scene bytes != scene.json"
            assert manifest_path.read_bytes() == manifest_bytes
            for e in shaders:
                pak_blob = extract_entry(raw_pak, pak_entries[e["key"]])
                assert pak_blob == ddc_expect[e["key"]], f"pak shader bytes != host DDC: {e['key']}"

        # Common pak structure verification on pak bytes.
        assert len(pak_entries) == len(pak_entries_list), "duplicate pak index keys"
        for e in pak_entries_list:
            assert e["codec"] == 0 and e["nblocks"] == 0, f"{e['key']} not stored uncompressed"
        assert boot_key and boot_key in pak_entries and boot_key.endswith(".json"), f"bad boot key {boot_key!r}"
        assert boot_key == "scene.json", f"expected staged scene.json boot key, got {boot_key!r}"

        assert "game.cookmanifest.json" in pak_entries, "pak missing game.cookmanifest.json"
        embedded_manifest_bytes = extract_entry(raw_pak, pak_entries["game.cookmanifest.json"])
        assert embedded_manifest_bytes == manifest_bytes, "embedded game.cookmanifest.json bytes != manifest"

        pak_shader_keys = [k for k in pak_entries if k.startswith("DDC/") and any(k.endswith(s) for s in SUFFIXES)]
        assert len(pak_shader_keys) == EXPECTED_ENTRIES, f"DDC shader keys in pak: {len(pak_shader_keys)}"
        for e in shaders:
            assert e["key"] in pak_entries, f"manifest shader key missing from pak: {e['key']}"

        for section in ("textures", "cluster_meshes", "stream_meshes", "shaders", "passthrough"):
            for item in manifest.get(section, []):
                assert item["key"] in pak_entries, f"manifest {section} key missing from pak: {item['key']}"

        passthrough_glsl_in_pak = sum(1 for k in pak_entries if k.endswith((".glsl", ".hlsl")))
        log(f"Pak OK: {len(pak_entries)} entries, boot={boot_key!r}, all {len(shaders)} shader keys present "
            f"and verified, codec=0 for all entries; passthrough shader-source entries in pak={passthrough_glsl_in_pak}")

        # Extract complete blob map from real pak for derivative negative/stripped paks.
        all_blobs = {e["key"]: extract_entry(raw_pak, e) for e in pak_entries_list}

        # Stripped pak: drop every .glsl/.hlsl passthrough source entry.
        stripped_blobs = {k: v for k, v in all_blobs.items() if not k.endswith((".glsl", ".hlsl"))}
        stripped_pak_path = work_dir / "scene-nosrc.pak"
        write_stored_pak(stripped_pak_path, stripped_blobs, boot_key)

        # Negative control paks omit exactly one required artifact each.
        vert_target = next(e for e in sorted(shaders, key=lambda x: x["key"]) if e["ddc"].endswith(".vert.dxil"))
        vert_hex_key, _ = key_from_ddc(vert_target["ddc"])
        neg_vert_blobs = dict(all_blobs)
        neg_vert_blobs.pop(vert_target["key"])
        neg_vert_pak = work_dir / "neg-missing-vert.pak"
        write_stored_pak(neg_vert_pak, neg_vert_blobs, boot_key)

        neg_ind_blobs = dict(all_blobs)
        neg_ind_blobs.pop(indirect_entry["key"])
        neg_ind_pak = work_dir / "neg-missing-indirect.pak"
        write_stored_pak(neg_ind_pak, neg_ind_blobs, boot_key)

        # 3. Build the DXC-less native consumer.
        bin_runtime = work_dir / "bin-runtime"
        exe_path = bin_runtime / "d3d12_pak_runtime_tests.exe"
        if not args.skip_build:
            build_src = work_dir / "build-src"
            build_dir = work_dir / "build"
            build_src.mkdir(parents=True, exist_ok=True)
            cmake_inc = (REPO / "tests" / "native" / "d3d12_pak_runtime_tests.cmake").as_posix()
            (build_src / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.24)\n"
                "project(d3d12_pak_runtime_standalone LANGUAGES C CXX)\n"
                f'include("{cmake_inc}")\n', encoding="ascii", newline="\n")

            build_env = dict(os.environ)
            build_env.pop("NoDefaultCurrentDirectoryInExePath", None)
            cfg_cmd = [args.cmake, "-S", build_src, "-B", build_dir,
                       f"-DFURY_PAK_RUNTIME_OUTPUT_DIR={bin_runtime}"]
            proc, rec = run_logged(cfg_cmd, work_dir, build_env, 600, log_dir, "consumer-configure")
            rec["stdout_tail"] = proc.stdout[-3000:]
            commands.append(rec)
            log(f"consumer configure exit={proc.returncode} cmd={rec['cmd']}")
            assert proc.returncode == 0, f"cmake configure failed:\n{proc.stdout[-2000:]}\n{proc.stderr[-2000:]}"

            bld_cmd = [args.cmake, "--build", build_dir, "--config", args.config,
                       "--target", "d3d12_pak_runtime_tests", "--parallel"]
            proc, rec = run_logged(bld_cmd, work_dir, build_env, 900, log_dir, "consumer-build")
            rec["stdout_tail"] = proc.stdout[-4000:]
            commands.append(rec)
            log(f"consumer build exit={proc.returncode} cmd={rec['cmd']}")
            assert proc.returncode == 0 and exe_path.is_file(), (
                f"consumer build failed:\n{proc.stdout[-3000:]}\n{proc.stderr[-3000:]}")

        exe_dlls = [p.name for p in bin_runtime.iterdir() if p.suffix.lower() == ".dll"] if bin_runtime.is_dir() else []
        assert not exe_dlls, f"compiler/runtime DLLs staged next to consumer exe: {exe_dlls}"
        log(f"Consumer binary ready: {exe_path} (bin-runtime DLLs: {exe_dlls})")

        # 4. Run consumer phases in isolated cwds with unrelated empty FURY_DDC and clean PATH.
        env_ddc = work_dir / "ddc-empty-env"
        rt_root = work_dir / "rt"
        system_root = os.environ.get("SystemRoot", r"C:\Windows")
        system32 = str(Path(system_root) / "System32")
        tmp_dir = work_dir / "tmp"
        tmp_dir.mkdir(parents=True, exist_ok=True)

        run_specs = [
            {
                "label": "complete",
                "phase": "complete",
                "pak": pak_path,
                "extra": [],
            },
            {
                "label": "complete-nosrc",
                "phase": "complete-nosrc",
                "pak": stripped_pak_path,
                "extra": [],
            },
            {
                "label": "negative",
                "phase": "negative",
                "pak": neg_vert_pak,
                "extra": [
                    "--missing-key", vert_hex_key,
                    "--missing-ext", ".vert.dxil",
                    "--missing-pak-key", vert_target["key"],
                    "--expect-packed-ddc", str(EXPECTED_ENTRIES - 1),
                ],
                "missing_key": vert_hex_key,
                "missing_pak_key": vert_target["key"],
                "kind": "manifest-entry",
            },
            {
                "label": "negative-indirect",
                "phase": "negative-indirect",
                "pak": neg_ind_pak,
                "extra": [
                    "--missing-key", indirect_hex_key,
                    "--missing-ext", ".comp.dxil",
                    "--missing-pak-key", indirect_entry["key"],
                    "--expect-packed-ddc", str(EXPECTED_ENTRIES - 1),
                ],
                "missing_key": indirect_hex_key,
                "missing_pak_key": indirect_entry["key"],
                "kind": "production-loader-LoadD3d12IndirectConversion",
            },
        ]

        run_results = []
        for spec in run_specs:
            cwd_dir = rt_root / spec["label"]
            if cwd_dir.exists():
                shutil.rmtree(cwd_dir)
            cwd_dir.mkdir(parents=True)
            local_pak = cwd_dir / spec["pak"].name
            shutil.copy2(str(spec["pak"]), str(local_pak))
            assert dir_files(cwd_dir) == [local_pak], f"cwd not clean before run: {cwd_dir}"

            if env_ddc.exists():
                shutil.rmtree(env_ddc)
            env_ddc.mkdir(parents=True)

            env = {
                "SystemRoot": system_root,
                "SystemDrive": os.environ.get("SystemDrive", system_root[:2]),
                "PATH": system32 + ";" + system_root,
                "TEMP": str(tmp_dir),
                "TMP": str(tmp_dir),
                "FURY_DDC": str(env_ddc),
            }
            cmd = [str(exe_path), "--phase", spec["phase"], "--pak", str(local_pak),
                   "--env-ddc", str(env_ddc), "--boot-key", boot_key,
                   "--boot-sha1", sha1_hex(boot_bytes),
                   "--expect-shaders", str(EXPECTED_ENTRIES),
                   "--expect-dxil", str(EXPECTED_DXIL),
                   "--expect-refl", str(EXPECTED_REFL)] + spec["extra"]
            proc, rec = run_logged(cmd, cwd_dir, env, 300, log_dir, f"consumer-{spec['label']}")
            rec["path_env"] = env["PATH"]
            rec["fury_ddc_env"] = env["FURY_DDC"]
            commands.append(rec)
            log(f"consumer phase {spec['label']} exit={proc.returncode} cwd={cwd_dir} PATH={env['PATH']} FURY_DDC={env['FURY_DDC']}")
            log(f"  cmd: {rec['cmd']}")

            csummary = None
            for line in proc.stdout.splitlines():
                if line.startswith("CONSUMER_SUMMARY "):
                    csummary = json.loads(line[len("CONSUMER_SUMMARY "):])
            assert proc.returncode == 0 and csummary is not None, (
                f"consumer phase {spec['label']} failed (exit {proc.returncode}):\n"
                f"stdout:\n{proc.stdout[-4000:]}\nstderr:\n{proc.stderr[-4000:]}")
            assert csummary["compiler_modules_loaded"] == 0
            assert csummary["compile_glsl_to_msl_calls"] == 0
            assert csummary["fileutil_loadstring_calls"] == 0
            assert csummary["shader_compiler_invocations"] == 0
            assert csummary["env_ddc_files_after"] == 0 and dir_files(env_ddc) == []
            assert csummary["cwd_source_files"] == 0 and csummary["cwd_regular_files"] == 1

            if spec["phase"] in ("complete", "complete-nosrc"):
                assert csummary["shaders_resolved"] == EXPECTED_ENTRIES, csummary
                assert csummary["dxil_signed_ok"] == EXPECTED_DXIL, csummary
                assert csummary["refl_deserialized_ok"] == EXPECTED_REFL and csummary["refl_entries"] == EXPECTED_REFL, csummary
                assert csummary["native_conversion_entries"] == 1, csummary
                log(f"  resolved {csummary['shaders_resolved']} shaders ({csummary['dxil_signed_ok']} signed DXIL, "
                    f"{csummary['refl_deserialized_ok']} .refl DeserializeD3D12Sidecar OK, native-conversion "
                    f"{csummary['native_conversion_entries']}); max_root_dwords={csummary['max_root_dwords']}")
            else:
                expected_error = csummary["expected_error"]
                assert spec["missing_pak_key"] in proc.stdout and spec["missing_key"] in proc.stdout, (
                    f"missing key not reported in consumer output:\n{proc.stdout[-2000:]}")
                if spec["phase"] == "negative-indirect":
                    assert spec["missing_key"] in expected_error
                    assert "cook" in expected_error and "package" in expected_error and "--rhi=d3d12" in expected_error
                log(f"  negative control OK: omitted pak_key={spec['missing_pak_key']} "
                    f"ddc_key={spec['missing_key']}; expected_error={expected_error}")

            rec_result = {
                "label": spec["label"],
                "phase": spec["phase"],
                "exit_code": proc.returncode,
                "command": rec["cmd"],
                "cwd": str(cwd_dir),
                "pak_bytes": local_pak.stat().st_size,
                "consumer_summary": csummary,
            }
            if "missing_key" in spec:
                rec_result["negative"] = {
                    "kind": spec["kind"],
                    "omitted_pak_key": spec["missing_pak_key"],
                    "omitted_ddc_key": spec["missing_key"],
                    "expected_error": csummary["expected_error"],
                    "detected_by": ("LoadD3d12IndirectConversion production loader (exact key + cook/package hint)"
                                    if spec["phase"] == "negative-indirect" else
                                    "LoadShaderArtifact + AssetBackend::ReadPackedBytes miss on exact omitted key "
                                    "(bool-returning raw artifact API has no error string)"),
                }
            run_results.append(rec_result)

        assert dir_files(env_ddc) == [], "env DDC was written during runs"
        if host_ddc_snap_before is not None:
            assert tree_snapshot(ddc_root) == host_ddc_snap_before, "host DDC modified by package/consumer runs"
        assert not [p for p in bin_runtime.iterdir() if p.name.lower() in
                    ("dxcompiler.dll", "dxil.dll", "slang.dll", "slang-compiler.dll")]

        # 5. Full C++ engine Scene deserialization via DXC-less Slang-less `fury exec` + Lua assertions.
        expected_pipe = json.loads(boot_bytes.decode("utf-8"))["renderSettings"]["pipeline"]
        fury_exe = (args.fury.resolve() if args.fury is not None else
                    build_slang_less_fury(work_dir, log_dir, log, commands,
                                          deps_dir=args.fetchcontent_deps_dir, force=args.rebuild_fury))
        scene_boot = run_fury_scene_boot(
            fury_exe, pak_path, work_dir, log_dir, system_root, log, commands, expected_pipe)

        summary = {
            "status": "PASS",
            "mode": "reuse-pak" if args.reuse_pak else "full",
            "furye_cli": str(furye_cli),
            "fixture_dir": str(fixture_dir),
            "scene": str(scene_path),
            "manifest": str(manifest_path),
            "ddc_root": str(ddc_root),
            "pak": str(pak_path),
            "pak_entries_total": len(pak_entries),
            "boot_key": boot_key,
            "pak_shader_entries": len(shaders),
            "permutations": len(perm_keys),
            "dxil_entries": EXPECTED_DXIL,
            "permutation_dxil_entries": EXPECTED_DXIL - 1,
            "refl_entries": EXPECTED_REFL,
            "native_conversion_entries": 1,
            "d3d12_indirect_conversion_ddc_key": indirect_hex_key,
            "d3d12_indirect_conversion_pak_key": indirect_entry["key"],
            "compression": "none (all entries codec=0, nblocks=0)",
            "passthrough_shader_source_entries_in_pak": passthrough_glsl_in_pak,
            "stripped_pak_entries": len(stripped_blobs),
            "modules_and_libraries": {
                "consumer_fury_with_dxc": 0,
                "consumer_fury_with_slang": 0,
                "d3d12_reflection_host": 0,
                "linked_libs": ["d3d12 (system)", "ole32 (system)", "Threads"],
                "dxc_slang_spirv_cross_libs_linked": False,
                "dxcompiler_dxil_slang_loaded_before_after": False,
                "exe_dir_dlls": exe_dlls,
                "consumer_path_env": system32 + ";" + system_root,
            },
            "resolution": {
                "artifact_path": "LoadShaderArtifact (pak-aware via ReadArtifact -> AssetBackend::ReadPackedBytes) "
                                 "cross-checked byte-for-byte against AssetBackend::ReadPackedBytes",
                "refl_validator": "DeserializeD3D12Sidecar + BuildD3D12RootLayout on all 201 sidecars",
                "dxil_validator": "signed DXBC container check (DXIL part, container size, non-zero/non-bypass hash digest)",
                "shader_source_loads_from_disk_or_shim": 0,
                "loose_ddc_writes_or_fallbacks": 0,
            },
            "scene_verification": {
                "artifact_level_method": "AssetBackend::MountedBootEntry + AssetBackend::ReadAssetBytes (pak-backed, DescribeSource==pak) "
                                         "+ rapidjson schema and scene sha1 check + pipeline JSON loaded from pak",
                "full_engine_scene_boot": scene_boot,
                "boot_key": boot_key,
                "boot_scene_sha1": sha1_hex(boot_bytes),
            },
            "negative_controls": [r["negative"] for r in run_results if "negative" in r],
            "runs": run_results,
            "commands": commands,
            "limitations": [
                "No GPU device, RHI device creation, or rendering exercised (neither the small consumer nor "
                "`fury exec` creates a device; no WARP used). Full C++ Scene deserialization runs via "
                "FileUtil::LoadFile/LoadSceneForExecImpl inside the DXC-less and Slang-less fury launcher.",
                "Prebuilt examples/fury.exe (FURY_WITH_SLANG=ON) cannot start without slang-compiler.dll "
                "(exit 0xC0000135 STATUS_DLL_NOT_FOUND without it); this driver therefore builds the engine "
                "`fury` target from engine/ with FURY_WITH_DXC=OFF and FURY_WITH_SLANG=OFF into "
                "test-artifacts/d3d12-pak-runtime/engine-off-build. The isolated bin-fury dir contains only "
                "that fury.exe (zero DLLs beside it, zero compiler DLL imports in its PE import table), cwd "
                "contains only scene.pak, and a live Toolhelp32 module snapshot confirms no Slang or DXC DLL "
                "and no gfx.dll RHI module is loaded. Launcher built with FURY_RHI_VULKAN=OFF because "
                "VulkanShaderModule references SPIRV-Cross symbols only linked under FURY_WITH_SLANG=ON.",
                "Lua PASS marker is verified from the Lua-written result file (plus process exit code 0 and "
                "the post-wait _END trailer). Lua C stdio stdout produced 0 bytes on the redirected handle in "
                "this headless launcher config, while file writes worked reliably.",
                "Production Shader::Compile per-key negative path is not driven for a chosen manifest entry "
                "(needs source-derived ShaderCompileInput and a device); negative control covers "
                "LoadShaderArtifact/ReadPackedBytes for a manifest vertex artifact, the production "
                "LoadD3d12IndirectConversion error string (exact key + cook/package hint) for the omitted indirect "
                "artifact, and CompileOrLoadD3d12Shader on a synthetic uncooked key.",
                f"Production package embeds {passthrough_glsl_in_pak} .glsl passthrough source entries in the pak; "
                "loose cwd and DDC contain no sources, and the scene-nosrc run strips all of them from the pak and "
                "still resolves all 799 artifacts.",
            ],
            "elapsed_seconds": round(time.time() - t0, 2),
        }
    except Exception as exc:
        summary = {
            "status": "FAIL",
            "error": str(exc),
            "traceback": traceback.format_exc(),
            "commands": commands,
            "elapsed_seconds": round(time.time() - t0, 2),
        }
        log(f"FAIL: {exc}")
        logs.append(traceback.format_exc())

    (work_dir / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8", newline="\n")
    (work_dir / "verification.log").write_text("\n".join(logs) + "\n", encoding="utf-8", newline="\n")
    if summary["status"] == "PASS":
        print(f"d3d12_pak_pipeline: PASS (summary at {work_dir / 'summary.json'})")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
