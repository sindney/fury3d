#!/usr/bin/env python3
"""Focused scene-level probe overlap and receiver checks (requires Pillow)."""

import argparse
import hashlib
import math
import os
import platform
import subprocess
import sys
from pathlib import Path

from PIL import Image


def capture(binary, cwd, script, arguments, output, log_path, backend, timeout):
    command = [str(binary), str(script)] + [str(value) for value in arguments]
    command += ["--rhi=" + backend, "--render-thread=0", "--screenshot", str(output),
                "--screenshot-frame", "30"]
    with open(log_path, "w", encoding="utf-8") as log:
        log.write("$ " + " ".join(command) + "\n")
        log.flush()
        proc = subprocess.run(command, cwd=cwd, stdout=log, stderr=subprocess.STDOUT,
                              timeout=timeout)
    if proc.returncode != 0 or not output.is_file():
        raise RuntimeError("capture failed; see " + str(log_path))
    extrema = Image.open(output).convert("RGB").getextrema()
    if not any(high > 8 for low, high in extrema):
        raise RuntimeError("capture is black; see " + str(log_path))


def difference(a_path, b_path):
    a = Image.open(a_path).convert("RGB")
    b = Image.open(b_path).convert("RGB")
    if a.size != b.size:
        raise RuntimeError("capture size mismatch")
    total = 0
    squared = 0
    maximum = 0
    changed = 0
    for ca, cb in zip(a.getdata(), b.getdata()):
        values = [abs(ca[i] - cb[i]) for i in range(3)]
        total += sum(values)
        squared += sum(value * value for value in values)
        maximum = max(maximum, max(values))
        changed += max(values) > 8
    count = a.width * a.height
    mse = squared / (count * 3)
    return {
        "mean": total / (count * 3),
        "max": maximum,
        "frac_gt_8": changed / count,
        "psnr": math.inf if mse == 0 else 20.0 * math.log10(255.0 / math.sqrt(mse)),
    }


def require_similar(name, a, b, edge_fraction_limit):
    metrics = difference(a, b)
    print("%s: mean=%.6f max=%d frac_gt_8=%.6f psnr=%s" % (
        name, metrics["mean"], metrics["max"], metrics["frac_gt_8"], metrics["psnr"]))
    if metrics["mean"] > 0.1 or metrics["frac_gt_8"] > edge_fraction_limit or metrics["psnr"] < 50.0:
        raise RuntimeError(name + " captures differ")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", default="examples/fury")
    parser.add_argument("--cwd", default="examples")
    parser.add_argument("--backend", default="opengl")
    parser.add_argument("--artifacts", default="/tmp/fury-apv-focused")
    parser.add_argument("--timeout", type=int, default=180)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parent.parent
    binary = (repo / args.binary).resolve()
    cwd = (repo / args.cwd).resolve()
    artifacts = Path(args.artifacts).resolve()
    artifacts.mkdir(parents=True, exist_ok=True)

    controlled = repo / "tests" / "lua" / "probe_render_smoke.lua"
    feature_root = cwd / "Projects" / "feature"
    controlled_hashes = []
    receiver_asset = artifacts / "receiver" / "ProbeVolumes" / "render.apv"
    receiver_argument = os.path.relpath(receiver_asset, feature_root)
    for name, kind, x in (("static", "static", 0), ("dynamic", "dynamic", 0),
                          ("static_moved", "static", 0.5), ("dynamic_moved", "dynamic", 0.5)):
        capture(binary, cwd, controlled, [artifacts / "receiver", "on", "noon", kind, x, receiver_argument],
                artifacts / (name + ".png"), artifacts / (name + ".log"), args.backend, args.timeout)
        controlled_hashes.append(sha256(receiver_asset))
    if len(set(controlled_hashes)) != 1:
        raise RuntimeError("receiver cases changed the baked asset")
    edge_fraction_limit = 0.0005 if platform.system() == "Windows" else 0.0001
    require_similar("static/dynamic", artifacts / "static.png", artifacts / "dynamic.png", edge_fraction_limit)
    require_similar("moved static/dynamic", artifacts / "static_moved.png", artifacts / "dynamic_moved.png",
                    edge_fraction_limit)
    moved = difference(artifacts / "dynamic.png", artifacts / "dynamic_moved.png")
    print("dynamic movement: mean=%.6f max=%d" % (moved["mean"], moved["max"]))
    if moved["max"] < 8:
        raise RuntimeError("moving the dynamic receiver did not change the probe-lit output")

    overlap = repo / "tests" / "lua" / "probe_overlap_render.lua"
    low_asset = artifacts / "overlap" / "ProbeVolumes" / "low.apv"
    high_asset = artifacts / "overlap" / "ProbeVolumes" / "high.apv"
    low_argument = os.path.relpath(low_asset, feature_root)
    high_argument = os.path.relpath(high_asset, feature_root)
    for mode in ("low", "high", "priority", "tie"):
        capture(binary, cwd, overlap, [artifacts / "overlap", mode, low_argument, high_argument],
                artifacts / (mode + ".png"), artifacts / (mode + ".log"), args.backend, args.timeout)
    if sha256(low_asset) == sha256(high_asset):
        raise RuntimeError("overlap assets are not distinct")
    require_similar("overlap priority", artifacts / "high.png", artifacts / "priority.png", edge_fraction_limit)
    require_similar("overlap stable tie", artifacts / "low.png", artifacts / "tie.png", edge_fraction_limit)
    print("probe_focused_render: PASS")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        sys.stderr.write("probe_focused_render FAIL: %s\n" % error)
        sys.exit(1)
