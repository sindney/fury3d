#!/usr/bin/env python3
"""Capture and validate the maintained Sponza probe scenarios (requires Pillow)."""

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

from PIL import Image


def difference(a_path, b_path):
    a = Image.open(a_path).convert("RGB")
    b = Image.open(b_path).convert("RGB")
    if a.size != b.size:
        raise RuntimeError("capture size mismatch")
    total = 0
    maximum = 0
    for ca, cb in zip(a.getdata(), b.getdata()):
        values = [abs(ca[i] - cb[i]) for i in range(3)]
        total += sum(values)
        maximum = max(maximum, max(values))
    return {"mean": total / (a.width * a.height * 3), "max": maximum}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", default="examples/fury")
    parser.add_argument("--cwd", default="examples")
    parser.add_argument("--backend", default="metal")
    parser.add_argument("--render-thread", default="1", choices=["0", "1"])
    parser.add_argument("--artifacts", default="/tmp/fury-apv-sponza")
    parser.add_argument("--timeout", type=int, default=240)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parent.parent
    binary = (repo / args.binary).resolve()
    cwd = (repo / args.cwd).resolve()
    artifacts = Path(args.artifacts).resolve()
    artifacts.mkdir(parents=True, exist_ok=True)
    script = cwd / "Projects" / "sponza_gi" / "SponzaGI.lua"
    cases = [
        ("open_on", "open", "on", "noon"),
        ("open_off", "open", "off", "noon"),
        ("covered_on", "covered", "on", "noon"),
        ("covered_no_sky", "covered", "no_sky", "noon"),
        ("covered_off", "covered", "off", "noon"),
        ("receivers_on", "receivers", "on", "noon"),
        ("seam_level", "seam", "level", "noon"),
        ("thin_wall_validity", "thin_wall", "validity", "noon"),
        ("thin_wall_retry", "thin_wall", "retry", "noon"),
        ("covered_sunset", "covered", "on", "sunset"),
    ]
    hashes = {}
    probe_cpu_ms = {}
    fallback_volumes = {}
    for name, scenario, mode, time_mode in cases:
        output = artifacts / (name + ".png")
        log_path = artifacts / (name + ".log")
        command = [str(binary), str(script), scenario, mode, time_mode,
                   "--rhi=" + args.backend, "--render-thread=" + args.render_thread,
                   "--screenshot", str(output), "--screenshot-frame", "120"]
        with open(log_path, "w", encoding="utf-8") as log:
            log.write("$ " + " ".join(command) + "\n")
            log.flush()
            proc = subprocess.run(command, cwd=cwd, stdout=log, stderr=subprocess.STDOUT,
                                  timeout=args.timeout)
        text = log_path.read_text(encoding="utf-8", errors="replace")
        if proc.returncode != 0 or not output.is_file() or "SponzaGI FAIL" in text:
            raise RuntimeError(name + " capture failed; see " + str(log_path))
        if "dirty texture" in text or "Failed to load image" in text:
            raise RuntimeError(name + " has uninitialized textures; see " + str(log_path))
        match = re.search(r"hash=([0-9a-f]{40})", text)
        if not match:
            raise RuntimeError(name + " has no semantic asset hash")
        hashes[name] = match.group(1)
        timing = re.search(r"probe_cpu_ms=([0-9.]+) fallback_volumes=(\d+)", text)
        if not timing:
            raise RuntimeError(name + " has no probe pass metrics")
        probe_cpu_ms[name] = float(timing.group(1))
        fallback_volumes[name] = int(timing.group(2))
        if fallback_volumes[name] != 0:
            raise RuntimeError(name + " used a volume upload fallback")
        sky_flag = re.search(r"sky_occlusion=(\d+)", text)
        if not sky_flag or int(sky_flag.group(1)) != (0 if mode == "no_sky" else 1):
            raise RuntimeError(name + " has the wrong live sky-occlusion state")
        if not any(high > 8 for low, high in Image.open(output).convert("RGB").getextrema()):
            raise RuntimeError(name + " capture is black")
        if time_mode == "sunset" and "sky-occlusion-only relight" not in text:
            raise RuntimeError("sunset is not labeled as sky-only relighting")
    if len(set(hashes.values())) != 1:
        raise RuntimeError("Sponza scenarios changed the probe asset hash")

    metrics = {}
    for name, on, off in (("open", "open_on", "open_off"), ("covered", "covered_on", "covered_off")):
        metrics[name + "_on_off"] = difference(artifacts / (on + ".png"), artifacts / (off + ".png"))
        if metrics[name + "_on_off"]["mean"] < 0.001:
            raise RuntimeError(name + " probe on/off output is indistinguishable")
    metrics["sky_occlusion_toggle"] = difference(artifacts / "covered_on.png", artifacts / "covered_no_sky.png")
    if metrics["sky_occlusion_toggle"]["mean"] < 0.001:
        raise RuntimeError("live sky-occlusion toggle has no visible effect")
    metrics["noon_sunset"] = difference(artifacts / "covered_on.png", artifacts / "covered_sunset.png")
    if metrics["noon_sunset"]["mean"] < 0.01:
        raise RuntimeError("noon/sunset output is indistinguishable")
    metrics["asset_hash"] = next(iter(hashes.values()))
    metrics["backend"] = args.backend
    metrics["render_thread"] = int(args.render_thread)
    metrics["probe_cpu_ms"] = probe_cpu_ms
    metrics["fallback_volumes"] = fallback_volumes
    (artifacts / "metrics.json").write_text(json.dumps(metrics, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(metrics, indent=2))
    print("probe_sponza_render: PASS")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        sys.stderr.write("probe_sponza_render FAIL: %s\n" % error)
        sys.exit(1)
