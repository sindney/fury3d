#!/usr/bin/env python3
"""Organic city island terrain generator (stdlib only, deterministic).

Usage from generate_city_assets.py:
  import city_terrain
  city_terrain.generate(CITY_DIR / "Terrain", load_terrain_tool,
                        ocean_dir=CITY_DIR.parent / "ocean")

Or standalone:
  python city_terrain.py --out <dir> [--ocean-dir examples/Projects/ocean]

Outputs: height.r16, height.json, height_preview.png, splat.png and the four
ground textures. Heightmap row r maps to z and column c to x; bilinear sampling
matches Terrain::GetHeight with the terrain node at the origin.
"""

import array
import importlib.util
import json
import math
from pathlib import Path
import random
import sys

RESOLUTION = 513
WORLD_SIZE_X = 20000.0
WORLD_SIZE_Z = 20000.0
HEIGHT_SCALE = 1200.0
WATER_LEVEL = 400.0
SEA_FLOOR_DEPTH = 2500.0
PLATEAU_HEIGHT = 600.0
CITY_HALF_SIZE = 3300.0
DEFAULT_SEED = 19

# Sidecar span: world height = heightBase + raw / 65535 * heightScale.
HEIGHT_BASE = -SEA_FLOOR_DEPTH
HEIGHT_SPAN = HEIGHT_SCALE - HEIGHT_BASE

COAST_A = 6120.0
COAST_B = 5950.0
COAST_P = 3.2
WARP_AMP = 2300.0
LOBE_AMP = 0.32

CITY_BLEND_CM = 1050.0
BEACH_TOP = 620.0
MUD_LO = 410.0
MUD_HI = 520.0
ROCK_LO = 0.26
ROCK_HI = 0.38

GROUND_NAMES = ("grass.png", "rock.png", "mud.png", "snow.png")
# The mud/B layer is shaded as beach sand (SetLayer index 2); keep it warm tan.
SAND_GROUND = ("mud.png", (198.0, 176.0, 128.0), 0.07, (165.0, 205.0))
OUTPUT_FILES = (
    "height.r16", "height.json", "height_preview.png", "splat.png",
) + GROUND_NAMES


def sstep(e0, e1, x):
    t = (x - e0) / (e1 - e0)
    if t <= 0.0:
        return 0.0
    if t >= 1.0:
        return 1.0
    return t * t * (3.0 - 2.0 * t)


def _clamp01(x):
    return 0.0 if x < 0.0 else (1.0 if x > 1.0 else x)


def _city_weight(x, z):
    """1 across [-3300, 3300]^2 (with texel margin) and 0 outside the collar."""
    qx = abs(x) - (CITY_HALF_SIZE + 30.0)
    qz = abs(z) - (CITY_HALF_SIZE + 30.0)
    sd = math.hypot(max(qx, 0.0), max(qz, 0.0)) + min(max(qx, qz), 0.0)
    return 1.0 - sstep(0.0, CITY_BLEND_CM, sd)


def build_heights(base, seed=DEFAULT_SEED):
    """Return 513*513 world heights in cm, row-major (row = z, col = x)."""
    res = RESOLUTION
    n = res - 1
    wsx = WORLD_SIZE_X
    wsz = WORLD_SIZE_Z
    step_x = wsx / n
    step_z = wsz / n

    rng = random.Random(seed)
    p_wx = base.Perlin(rng)
    p_wz = base.Perlin(rng)
    p_lobe = base.Perlin(rng)
    p_det = base.Perlin(rng)
    p_micro = base.Perlin(rng)
    p_rel = base.Perlin(rng)
    p_bch = base.Perlin(rng)

    wx_off = p_wx.fbm_grid(res, 3, 3)
    wz_off = p_wz.fbm_grid(res, 3, 3)
    lobe = p_lobe.fbm_grid(res, 3, 2)
    det = p_det.fbm_grid(res, 18, 3)
    micro = p_micro.fbm_grid(res, 42, 2)
    rel = p_rel.fbm_grid(res, 5, 3)
    bch = p_bch.fbm_grid(res, 6, 2)

    inv_p = 1.0 / COAST_P
    coast_q = [0.0] * (res * res)
    bump = [0.0] * (res * res)
    for r in range(res):
        z = (r / n - 0.5) * wsz
        row = r * res
        for c in range(res):
            x = (c / n - 0.5) * wsx
            i = row + c
            wx = x + WARP_AMP * wx_off[i]
            wz = z + WARP_AMP * wz_off[i]
            q = ((abs(wx) / COAST_A) ** COAST_P
                 + (abs(wz) / COAST_B) ** COAST_P) ** inv_p
            coast_q[i] = q - LOBE_AMP * lobe[i]
            bump[i] = 90.0 * det[i] + 35.0 * micro[i]

    # Convert normalized coast metric to signed cm inland from the waterline.
    heights = [0.0] * (res * res)
    for r in range(res):
        z = (r / n - 0.5) * wsz
        row = r * res
        r0 = r - 1 if r > 0 else 0
        r1 = r + 1 if r < n else n
        row_dz = (r1 - r0) * step_z
        for c in range(res):
            x = (c / n - 0.5) * wsx
            i = row + c
            c0 = c - 1 if c > 0 else 0
            c1 = c + 1 if c < n else n
            gx = (coast_q[row + c1] - coast_q[row + c0]) / ((c1 - c0) * step_x)
            gz = (coast_q[r1 * res + c] - coast_q[r0 * res + c]) / row_dz
            grad = math.hypot(gx, gz)
            if grad < 1.0 / 30000.0:
                grad = 1.0 / 30000.0
            s = (1.0 - coast_q[i]) / grad

            lb = 2600.0 + 2600.0 * bch[i]
            h_target = PLATEAU_HEIGHT + max(0.0, 65.0 + 330.0 * rel[i])
            bluff = sstep(0.04, 0.20, lobe[i])
            terrace = 120.0 * bluff * sstep(760.0, 1050.0, s)
            if s >= 0.0:
                t = s / lb
                if t > 1.0:
                    t = 1.0
                h_beach = WATER_LEVEL + (BEACH_TOP - WATER_LEVEL) * (1.0 - (1.0 - t) ** 1.75)
                hill_w = sstep(lb * 0.8, lb * 2.2, s)
                detail_fade = max(0.0, 1.0 - s / 3000.0)
                h_base = (h_beach * (1.0 - hill_w) + h_target * hill_w
                          + bump[i] * sstep(0.0, 250.0, s) * detail_fade
                          * (1.0 - 0.65 * sstep(250.0, 1600.0, s)) + terrace)
            else:
                # Smooth monotonic offshore drop keeps shore foam off shoals.
                u = sstep(0.0, 7000.0, -s)
                h_base = WATER_LEVEL - (WATER_LEVEL - HEIGHT_BASE) * (0.25 * u + 0.75 * u * u)

            edge = sstep(8600.0, 9800.0, max(abs(x), abs(z)))
            if edge > 0.0:
                h_base = h_base * (1.0 - edge) + HEIGHT_BASE * edge
            wc = _city_weight(x, z)
            heights[i] = PLATEAU_HEIGHT * wc + h_base * (1.0 - wc)
    return heights


def build_splat(base, heights):
    """RGBA weights: R grass, G rock, B mud/sand, A snow (always 0)."""
    res = RESOLUTION
    n = res - 1
    step_x = WORLD_SIZE_X / n
    step_z = WORLD_SIZE_Z / n
    pix = bytearray(res * res * 4)
    for r in range(res):
        r0 = r - 1 if r > 0 else 0
        r1 = r + 1 if r < n else n
        rowdz = (r1 - r0) * step_z
        row = r * res
        for c in range(res):
            c0 = c - 1 if c > 0 else 0
            c1 = c + 1 if c < n else n
            i = row + c
            dhdx = (heights[row + c1] - heights[row + c0]) / ((c1 - c0) * step_x)
            dhdz = (heights[r1 * res + c] - heights[r0 * res + c]) / rowdz
            slope = 1.0 - 1.0 / math.sqrt(dhdx * dhdx + dhdz * dhdz + 1.0)
            w_rock = sstep(ROCK_LO, ROCK_HI, slope)
            rem = 1.0 - w_rock
            w_mud = (1.0 - sstep(MUD_LO, MUD_HI, heights[i])) * rem
            w_grass = rem - w_mud
            g = int(w_grass * 255.0 + 0.5)
            rk = int(w_rock * 255.0 + 0.5)
            m = int(w_mud * 255.0 + 0.5)
            err = 255 - (g + rk + m)
            if err:
                quad = [g, rk, m]
                k = quad.index(max(quad))
                quad[k] += err
                g, rk, m = quad
            o = i * 4
            pix[o] = g
            pix[o + 1] = rk
            pix[o + 2] = m
            pix[o + 3] = 0
    return bytes(pix)


def _write_heightmap(base, out_dir, heights):
    base_h = HEIGHT_BASE
    span = HEIGHT_SPAN
    enc = [_clamp01((h - base_h) / span) for h in heights]
    raw = [int(v * 65535.0 + 0.5) for v in enc]
    arr = array.array("H", raw)
    if sys.byteorder == "big":
        arr.byteswap()
    (out_dir / "height.r16").write_bytes(arr.tobytes())
    sidecar = {
        "heightBase": base_h,
        "heightScale": span,
        "resolution": RESOLUTION,
        "worldSizeX": WORLD_SIZE_X,
        "worldSizeZ": WORLD_SIZE_Z,
    }
    with (out_dir / "height.json").open("w", encoding="utf-8", newline="\n") as f:
        f.write(json.dumps(sidecar, indent=2, sort_keys=True) + "\n")
    gray = bytes(int(v * 255.0 + 0.5) for v in enc)
    base.write_png(str(out_dir / "height_preview.png"), RESOLUTION, RESOLUTION, 0, gray)
    return sidecar


def _write_grounds(base, out_dir, ocean_dir, seed):
    sources = {}
    ground_defs = {g[0]: g for g in base.GROUNDS}
    ground_defs["mud.png"] = SAND_GROUND
    for idx, name in enumerate(GROUND_NAMES):
        # mud.png is always generated sand, never the brown ocean mud albedo.
        src = Path(ocean_dir) / name if (ocean_dir is not None and name != "mud.png") else None
        dest = out_dir / name
        if src is not None and src.is_file():
            dest.write_bytes(src.read_bytes())
            sources[name] = "copied"
        else:
            _n, color, lum, rough = ground_defs[name]
            perlin = base.Perlin(random.Random(seed * 31 + idx))
            pixels = base.build_ground(name, color, lum, rough, perlin)
            base.write_png(str(dest), 256, 256, 6, pixels)
            sources[name] = "sand" if name == "mud.png" else "generated"
    return sources


def generate(out_dir, load_terrain_tool, ocean_dir=None, seed=DEFAULT_SEED):
    """Generate city island terrain assets into out_dir and return a summary."""
    base = load_terrain_tool() if callable(load_terrain_tool) else load_terrain_tool
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    heights = build_heights(base, seed=seed)
    sidecar = _write_heightmap(base, out_dir, heights)
    splat = build_splat(base, heights)
    base.write_png(str(out_dir / "splat.png"), RESOLUTION, RESOLUTION, 6, splat)
    sources = _write_grounds(base, out_dir, ocean_dir, seed)

    radii = coast_radii(heights)
    mean_r = sum(radii) / len(radii)
    return {
        "out_dir": str(out_dir),
        "seed": seed,
        "resolution": RESOLUTION,
        "heightBase": sidecar["heightBase"],
        "heightScale": sidecar["heightScale"],
        "waterLevel": WATER_LEVEL,
        "plateauHeight": PLATEAU_HEIGHT,
        "coastRadius": {"min": min(radii), "mean": mean_r, "max": max(radii)},
        "textures": sources,
    }


def decode_heights(raw_u16, sidecar):
    """Convert uint16 r16 values to world heights in cm."""
    base_h = float(sidecar["heightBase"])
    step = float(sidecar["heightScale"]) / 65535.0
    return [base_h + v * step for v in raw_u16]


def load_heights(out_dir):
    """Read height.r16 + height.json from out_dir; returns (heights_cm, sidecar)."""
    out_dir = Path(out_dir)
    sidecar = json.loads((out_dir / "height.json").read_text())
    raw = array.array("H")
    data = (out_dir / "height.r16").read_bytes()
    raw.frombytes(data)
    if sys.byteorder == "big":
        raw.byteswap()
    return decode_heights(raw, sidecar), sidecar


def _grid_xy(x, z, resolution, world_size_x, world_size_z):
    n = resolution - 1
    gx = (x + world_size_x * 0.5) / world_size_x * n
    gz = (z + world_size_z * 0.5) / world_size_z * n
    gx = min(float(n), max(0.0, gx))
    gz = min(float(n), max(0.0, gz))
    return gx, gz


def sample_height(heights, x, z, resolution=RESOLUTION,
                  world_size_x=WORLD_SIZE_X, world_size_z=WORLD_SIZE_Z):
    """Bilinear height in cm at local world (x, z), matching Terrain::GetHeight."""
    n = resolution - 1
    gx, gz = _grid_xy(x, z, resolution, world_size_x, world_size_z)
    x0 = int(gx)
    z0 = int(gz)
    x1 = min(x0 + 1, n)
    z1 = min(z0 + 1, n)
    tx = gx - x0
    tz = gz - z0
    h00 = heights[z0 * resolution + x0]
    h10 = heights[z0 * resolution + x1]
    h01 = heights[z1 * resolution + x0]
    h11 = heights[z1 * resolution + x1]
    return (h00 * (1.0 - tx) + h10 * tx) * (1.0 - tz) + (h01 * (1.0 - tx) + h11 * tx) * tz


def slope_at(heights, x, z, resolution=RESOLUTION,
             world_size_x=WORLD_SIZE_X, world_size_z=WORLD_SIZE_Z):
    """Slope metric 1 - cos(theta) matching build_splat (0 flat, ~1 vertical)."""
    n = resolution - 1
    gx, gz = _grid_xy(x, z, resolution, world_size_x, world_size_z)
    c = int(gx + 0.5)
    r = int(gz + 0.5)
    c0 = c - 1 if c > 0 else 0
    c1 = c + 1 if c < n else n
    r0 = r - 1 if r > 0 else 0
    r1 = r + 1 if r < n else n
    dx = (heights[r * resolution + c1] - heights[r * resolution + c0]) / ((c1 - c0) * world_size_x / n)
    dz = (heights[r1 * resolution + c] - heights[r0 * resolution + c]) / ((r1 - r0) * world_size_z / n)
    return 1.0 - 1.0 / math.sqrt(dx * dx + dz * dz + 1.0)


def sample_splat(splat, x, z, resolution=RESOLUTION,
                 world_size_x=WORLD_SIZE_X, world_size_z=WORLD_SIZE_Z):
    """Nearest-texel splat weights (grass, rock, mud, snow) in [0, 1]."""
    gx, gz = _grid_xy(x, z, resolution, world_size_x, world_size_z)
    i = int(gz + 0.5) * resolution + int(gx + 0.5)
    o = i * 4
    return (splat[o] / 255.0, splat[o + 1] / 255.0, splat[o + 2] / 255.0, splat[o + 3] / 255.0)


def coast_radii(heights, count=360, water_level=WATER_LEVEL,
                r_start=2000.0, r_end=9800.0, step=10.0, resolution=RESOLUTION,
                world_size=WORLD_SIZE_X):
    """First land-to-water crossing radius (cm) along rays from the origin."""
    radii = []
    for k in range(count):
        ang = 2.0 * math.pi * k / count
        ca = math.cos(ang)
        sa = math.sin(ang)
        prev_r = r_start
        prev_v = sample_height(heights, prev_r * ca, prev_r * sa, resolution, world_size, world_size) - water_level
        hit = None
        r = r_start + step
        while r <= r_end:
            v = sample_height(heights, r * ca, r * sa, resolution, world_size, world_size) - water_level
            if prev_v >= 0.0 and v < 0.0:
                hit = prev_r + step * prev_v / (prev_v - v)
                break
            prev_r = r
            prev_v = v
            r += step
        radii.append(hit if hit is not None else r_end)
    return radii


def load_terrain_tool_default():
    path = Path(__file__).resolve().parents[3] / "tools" / "gen_terrain_assets.py"
    spec = importlib.util.spec_from_file_location("fury_gen_terrain", str(path))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main(argv=None):
    import argparse
    repo = Path(__file__).resolve().parents[3]
    ap = argparse.ArgumentParser(description="Generate the city island terrain assets")
    ap.add_argument("--out", required=True, help="output Terrain directory")
    ap.add_argument("--ocean-dir", default=str(repo / "examples" / "Projects" / "ocean"),
                    help="source ground textures to reuse; pass '' for generated fallback")
    ap.add_argument("--seed", type=int, default=DEFAULT_SEED)
    args = ap.parse_args(argv)
    ocean_dir = args.ocean_dir or None
    summary = generate(args.out, load_terrain_tool_default, ocean_dir=ocean_dir, seed=args.seed)
    print("[city_terrain] wrote terrain to %s (coast radius min/mean/max %.0f/%.0f/%.0f cm)"
          % (summary["out_dir"], summary["coastRadius"]["min"],
             summary["coastRadius"]["mean"], summary["coastRadius"]["max"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
