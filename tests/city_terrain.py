#!/usr/bin/env python3
"""Tests for examples/Projects/city/city_terrain.py (stdlib only).

Run from the repo root: python -I tests/city_terrain.py
"""

import array
import importlib.util
import json
import math
from pathlib import Path
import random
import sys
import tempfile
import time

REPO = Path(__file__).resolve().parent.parent
CITY_DIR = REPO / "examples" / "Projects" / "city"
OCEAN_DIR = REPO / "examples" / "Projects" / "ocean"
TERRAIN_FILES = (
    "height.r16", "height.json", "height_preview.png", "splat.png",
    "grass.png", "rock.png", "mud.png", "snow.png",
)

DATA = {}


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, str(path))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_plateau_flatness():
    ct = DATA["ct"]
    heights = DATA["heights"]
    splat = DATA["splat"]
    res = ct.RESOLUTION
    ws = ct.WORLD_SIZE_X
    worst = 0.0
    count = 0
    for r in range(res):
        z = (r / (res - 1) - 0.5) * ws
        if abs(z) > 3300.0:
            continue
        for c in range(res):
            x = (c / (res - 1) - 0.5) * ws
            if abs(x) <= 3300.0:
                count += 1
                worst = max(worst, abs(heights[r * res + c] - 600.0))
    assert count > 25000
    assert worst < 0.06, "texel deviation %.4f cm" % worst

    worst_sample = 0.0
    for i in range(67):
        for j in range(67):
            x = -3300.0 + i * 100.0
            z = -3300.0 + j * 100.0
            worst_sample = max(worst_sample, abs(ct.sample_height(heights, x, z) - 600.0))
    rng = random.Random(11)
    for _ in range(500):
        x = rng.uniform(-3300.0, 3300.0)
        z = rng.uniform(-3300.0, 3300.0)
        worst_sample = max(worst_sample, abs(ct.sample_height(heights, x, z) - 600.0))
    assert worst_sample < 0.05, "bilinear plateau deviation %.4f cm" % worst_sample

    for _ in range(200):
        x = rng.uniform(-3300.0, 3300.0)
        z = rng.uniform(-3300.0, 3300.0)
        g, rk, m, s = ct.sample_splat(splat, x, z)
        assert g > 0.98 and rk == 0.0 and s == 0.0


def test_above_below_ocean_and_relief():
    ct = DATA["ct"]
    heights = DATA["heights"]
    assert abs(ct.sample_height(heights, 0.0, 0.0) - 600.0) < 0.05
    for x, z in ((9800, 9800), (-9800, 9800), (9800, -9800), (-9800, -9800), (9900, 0), (0, -9900)):
        h = ct.sample_height(heights, x, z)
        assert h < 0.0 and abs(h - (-2500.0)) < 0.1, "border sample %.2f" % h

    res = ct.RESOLUTION
    ws = ct.WORLD_SIZE_X
    land = [h for h in heights if h > 400.0]
    land_frac = len(land) / len(heights)
    assert 0.20 < land_frac < 0.50, "land fraction %.3f" % land_frac
    assert min(heights) <= -2499.9

    outer_land = []
    collar = []
    for r in range(res):
        z = (r / (res - 1) - 0.5) * ws
        for c in range(res):
            x = (c / (res - 1) - 0.5) * ws
            h = heights[r * res + c]
            m = max(abs(x), abs(z))
            if m > 4400.0 and h > 540.0:
                outer_land.append(h)
            if 3300.0 < m <= 3420.0 and h > 400.0:
                collar.append(h)
    assert outer_land
    assert max(outer_land) > 720.0, "inland relief too flat: %.1f" % max(outer_land)
    assert max(outer_land) < 1000.0, "inland relief too tall: %.1f" % max(outer_land)
    assert sum(1 for h in outer_land if h > 650.0) > 500
    assert min(collar) > 590.0 and max(collar) < 680.0, (min(collar), max(collar))


def test_coastline_irregular():
    ct = DATA["ct"]
    heights = DATA["heights"]
    radii = ct.coast_radii(heights, count=360)
    rmin = min(radii)
    rmax = max(radii)
    mean = sum(radii) / len(radii)
    std = math.sqrt(sum((r - mean) ** 2 for r in radii) / len(radii))
    assert 5000.0 < rmin < 6000.0, "min radius %.0f" % rmin
    assert 7000.0 < rmax < 8800.0, "max radius %.0f" % rmax
    # Waterline must clear every corner of the +/-3300 square (corner radius 4667).
    assert rmin > 4667.0 + 300.0
    assert 11000.0 <= 2.0 * mean <= 14000.0, "mean diameter %.0f cm" % (2.0 * mean)
    assert (rmax - rmin) / mean > 0.25
    assert std / mean > 0.07

    def smooth(w):
        return [sum(radii[(k + j) % 360] for j in range(-w, w + 1)) / (2 * w + 1)
                for k in range(360)]

    sm = smooth(12)
    peaks = sum(1 for k in range(360) if sm[k] > sm[k - 1] and sm[k] >= sm[(k + 1) % 360])
    valleys = sum(1 for k in range(360) if sm[k] < sm[k - 1] and sm[k] <= sm[(k + 1) % 360])
    assert peaks >= 5 and valleys >= 5, (peaks, valleys)

    base_curve = smooth(18)
    rms = math.sqrt(sum((radii[k] - base_curve[k]) ** 2 for k in range(360)) / 360)
    assert 20.0 < rms < 400.0 and rms < 0.5 * std, "detail rms %.1f" % rms
    DATA["coast_stats"] = (rmin, mean, rmax)


def test_beach_and_splat_classes():
    ct = DATA["ct"]
    base = DATA["base"]
    heights = DATA["heights"]
    w, h, ctype, px = base.parse_png(str(DATA["dir_a"] / "splat.png"))
    assert (w, h, ctype) == (513, 513, 6)
    for i in range(w * h):
        o = i * 4
        assert px[o + 3] == 0, "nonzero snow weight"
        assert px[o] + px[o + 1] + px[o + 2] == 255

    radii = ct.coast_radii(heights, count=72)
    widths = []
    for k, rw in enumerate(radii):
        ang = 2.0 * math.pi * k / 72
        ca, sa = math.cos(ang), math.sin(ang)
        d_sand = None
        d_grass = None
        for step in range(1, 400):
            d = step * 10.0
            g, rk, m, s = ct.sample_splat(DATA["splat"], (rw - d) * ca, (rw - d) * sa)
            if d_sand is None and m >= 0.5:
                d_sand = d
            if d_grass is None and g > 0.5 and m < 0.5:
                d_grass = d
                break
        assert d_sand is not None and d_sand <= 150.0, "sand start %.0f cm" % (d_sand or -1)
        assert d_grass is not None and 150.0 <= d_grass <= 2500.0, "beach width %.0f cm" % (d_grass or -1)
        widths.append(d_grass)
    mean_w = sum(widths) / len(widths)
    assert max(widths) - min(widths) >= 300.0, "uniform beach widths %s" % widths
    assert 300.0 <= mean_w <= 1200.0

    rng = random.Random(23)
    for _ in range(150):
        x = rng.uniform(-3100.0, 3100.0)
        z = rng.uniform(-3100.0, 3100.0)
        g, rk, m, s = ct.sample_splat(DATA["splat"], x, z)
        assert g > 0.98 and rk == 0.0 and s == 0.0, (g, rk, m, s)

    res = ct.RESOLUTION
    step = ct.WORLD_SIZE_X / (res - 1)
    land_count = 0
    rock_land = 0
    bin_shore = []
    bin_mid = []
    bin_inland = []
    for r in range(1, res - 1):
        z = (r / (res - 1) - 0.5) * ct.WORLD_SIZE_Z
        for c in range(1, res - 1):
            i = r * res + c
            x = (c / (res - 1) - 0.5) * ct.WORLD_SIZE_X
            dx = (heights[i + 1] - heights[i - 1]) / (2 * step)
            dz = (heights[i + res] - heights[i - res]) / (2 * step)
            slope = 1.0 - 1.0 / math.sqrt(dx * dx + dz * dz + 1.0)
            g, rk_b, m, _s = (px[i * 4 + k] for k in range(4))
            if slope < 0.2:
                h_cm = heights[i]
                if 405.0 <= h_cm <= 420.0:
                    bin_shore.append(m / 255.0)
                elif 445.0 <= h_cm <= 465.0:
                    bin_mid.append(m / 255.0)
                elif 540.0 <= h_cm <= 900.0:
                    bin_inland.append(m / 255.0)
            if rk_b > 0:
                assert slope > 0.25, "rock below rock threshold on slope %.3f" % slope
            if rk_b >= 128:
                assert slope >= 0.30, "rock dominant on gentle slope %.3f" % slope
                if abs(x) <= 3300.0 and abs(z) <= 3300.0:
                    raise AssertionError("rock on city plateau")
            if heights[i] > 400.0:
                land_count += 1
                if rk_b >= 128:
                    rock_land += 1
    assert bin_shore and bin_mid and bin_inland
    mean_shore = sum(bin_shore) / len(bin_shore)
    mean_mid = sum(bin_mid) / len(bin_mid)
    mean_inland = sum(bin_inland) / len(bin_inland)
    assert mean_shore > 0.9 and 0.05 < mean_mid < 0.85 and mean_inland < 0.02, (
        mean_shore, mean_mid, mean_inland)
    assert 0 < rock_land < 0.08 * land_count, (rock_land, land_count)
    DATA["beach_stats"] = (min(widths), mean_w, max(widths))
    DATA["rock_land"] = rock_land


def test_output_encoding_and_helpers():
    ct = DATA["ct"]
    base = DATA["base"]
    out = DATA["dir_a"]
    r16 = (out / "height.r16").read_bytes()
    assert len(r16) == 2 * 513 * 513 == 526338
    raw = array.array("H")
    raw.frombytes(r16)
    if sys.byteorder == "big":
        raw.byteswap()
    sc = json.loads((out / "height.json").read_text())
    assert sc["resolution"] == 513
    assert sc["worldSizeX"] == 20000.0 and sc["worldSizeZ"] == 20000.0
    assert abs(sc["heightScale"] - 3700.0) < 1e-6 and abs(sc["heightBase"] + 2500.0) < 1e-6
    heights, sc_loaded = ct.load_heights(out)
    assert sc_loaded == sc and len(heights) == len(raw) == 513 * 513
    for i in (0, 256, 100000, 256 * 513 + 256, len(raw) - 1):
        expect = sc["heightBase"] + raw[i] * (sc["heightScale"] / 65535.0)
        assert abs(heights[i] - expect) < 1e-6

    w, h, ctype, gray = base.parse_png(str(out / "height_preview.png"))
    assert (w, h, ctype) == (513, 513, 0) and len(gray) == 513 * 513
    center_gray = gray[256 * 513 + 256]
    assert abs(center_gray - round(3100.0 / 3700.0 * 255.0)) <= 1
    assert all(gray[c] == 0 for c in range(513))
    assert len(set(gray)) > 40

    # Exact grid coordinate and midpoint interpolation match manual bilinear.
    step = 20000.0 / 512.0
    c0 = 200
    r0 = 300
    assert abs(ct.sample_height(heights, (c0 / 512.0 - 0.5) * 20000.0, (r0 / 512.0 - 0.5) * 20000.0)
               - heights[r0 * 513 + c0]) < 1e-6
    mid_x = ((c0 + 0.5) / 512.0 - 0.5) * 20000.0
    mid_z = (r0 / 512.0 - 0.5) * 20000.0
    avg = 0.5 * (heights[r0 * 513 + c0] + heights[r0 * 513 + c0 + 1])
    assert abs(ct.sample_height(heights, mid_x, mid_z) - avg) < 1e-4
    assert abs(ct.sample_height(heights, 50000.0, -50000.0)
               - ct.sample_height(heights, 10000.0, -10000.0)) < 1e-6
    assert ct.slope_at(heights, 0.0, 0.0) < 0.05
    g, rk, m, s = ct.sample_splat(DATA["splat"], 1200.0, -900.0)
    assert all(0.0 <= v <= 1.0 for v in (g, rk, m, s)) and abs(g + rk + m + s - 1.0) < 1e-9


def test_determinism_and_texture_reuse():
    ct = DATA["ct"]
    base = DATA["base"]
    tmp = DATA["tmp"]
    dir_a = DATA["dir_a"]
    dir_b = DATA["dir_b"]

    repeat = tmp / "repeat"
    s_rep = ct.generate(repeat, DATA["load_tool"], ocean_dir=OCEAN_DIR)
    for name in TERRAIN_FILES:
        assert (repeat / name).read_bytes() == (dir_a / name).read_bytes(), name + " differs"
    assert s_rep["coastRadius"] == DATA["summary_a"]["coastRadius"]

    for name in ("grass.png", "rock.png", "snow.png"):
        assert (dir_a / name).read_bytes() == (OCEAN_DIR / name).read_bytes(), name
        assert DATA["summary_a"]["textures"][name] == "copied"
    assert DATA["summary_a"]["textures"]["mud.png"] == "sand"
    assert (dir_a / "mud.png").read_bytes() != (OCEAN_DIR / "mud.png").read_bytes()
    assert _is_tan_sand(base, dir_a / "mud.png")
    for name in ("height.r16", "height.json", "height_preview.png", "splat.png"):
        assert (dir_a / name).read_bytes() == (dir_b / name).read_bytes(), name

    for name in ("grass.png", "rock.png", "mud.png", "snow.png"):
        w, h, ctype, px = base.parse_png(str(dir_b / name))
        assert (w, h, ctype) == (256, 256, 6) and len(px) == 256 * 256 * 4
    assert _is_tan_sand(base, dir_b / "mud.png")
    for name in ("grass.png", "rock.png", "snow.png"):
        assert DATA["summary_b"]["textures"][name] == "generated"
    assert DATA["summary_b"]["textures"]["mud.png"] == "sand"
    assert (dir_b / "grass.png").read_bytes() != (OCEAN_DIR / "grass.png").read_bytes()

    partial_src = tmp / "partial_ocean"
    partial_src.mkdir()
    (partial_src / "grass.png").write_bytes((OCEAN_DIR / "grass.png").read_bytes())
    partial_out = tmp / "partial_out"
    s_part = ct.generate(partial_out, DATA["load_tool"], ocean_dir=partial_src)
    assert s_part["textures"]["grass.png"] == "copied"
    assert (partial_out / "grass.png").read_bytes() == (OCEAN_DIR / "grass.png").read_bytes()
    for name in ("rock.png", "snow.png"):
        assert s_part["textures"][name] == "generated"
        assert (partial_out / name).read_bytes() == (dir_b / name).read_bytes()
    assert s_part["textures"]["mud.png"] == "sand"
    assert (partial_out / "mud.png").read_bytes() == (dir_b / "mud.png").read_bytes()


def _is_tan_sand(base, path):
    w, h, ctype, px = base.parse_png(str(path))
    n = w * h
    mr = sum(px[0::4]) / n
    mg = sum(px[1::4]) / n
    mb = sum(px[2::4]) / n
    return 170.0 < mr < 225.0 and mr > mg > mb and (mr - mb) > 50.0 and 105.0 < mb < 155.0


TESTS = (
    ("plateau flatness +/-3300", test_plateau_flatness),
    ("above/below ocean and low relief", test_above_below_ocean_and_relief),
    ("irregular non-circular coast", test_coastline_irregular),
    ("beach and inland splat classes", test_beach_and_splat_classes),
    ("output encoding and sampling helpers", test_output_encoding_and_helpers),
    ("determinism and texture reuse", test_determinism_and_texture_reuse),
)


def main():
    t0 = time.perf_counter()
    ct = load_module("city_terrain", CITY_DIR / "city_terrain.py")
    gen_city = load_module("generate_city_assets", CITY_DIR / "generate_city_assets.py")
    load_tool = gen_city.load_terrain_tool
    base = load_tool()
    DATA.update(ct=ct, load_tool=load_tool, base=base)

    failures = []
    with tempfile.TemporaryDirectory(prefix="city_terrain_test_") as tmp_str:
        tmp = Path(tmp_str)
        dir_a = tmp / "with_ocean"
        dir_b = tmp / "fallback"
        sa = ct.generate(dir_a, load_tool, ocean_dir=OCEAN_DIR)
        sb = ct.generate(dir_b, load_tool, ocean_dir=None)
        heights, sc = ct.load_heights(dir_a)
        DATA.update(tmp=tmp, dir_a=dir_a, dir_b=dir_b, summary_a=sa, summary_b=sb,
                    heights=heights, sidecar=sc)
        DATA["splat"] = base.parse_png(str(dir_a / "splat.png"))[3]

        for label, fn in TESTS:
            ts = time.perf_counter()
            try:
                fn()
            except Exception as exc:
                failures.append(label)
                print("[FAIL] %-36s %s (%.2fs)" % (label, exc, time.perf_counter() - ts))
            else:
                print("[PASS] %-36s (%.2fs)" % (label, time.perf_counter() - ts))

    if DATA.get("coast_stats"):
        rmin, mean, rmax = DATA["coast_stats"]
        print("coast radius min/mean/max cm: %.0f / %.0f / %.0f (mean diameter %.0f cm)"
              % (rmin, mean, rmax, 2.0 * mean))
    if DATA.get("beach_stats"):
        bmin, bmean, bmax = DATA["beach_stats"]
        print("beach width (waterline to grass dominant) min/mean/max cm: %.0f / %.0f / %.0f"
              % (bmin, bmean, bmax))
    if "rock_land" in DATA:
        print("rock-dominant land texels: %d" % DATA["rock_land"])
    print("overall: %s in %.2fs" % ("FAIL (%d)" % len(failures) if failures else "PASS", time.perf_counter() - t0))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
