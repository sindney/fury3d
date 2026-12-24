#!/usr/bin/env python3
"""Generate the city merge manifest and island terrain (stdlib only).

Run from the repository root:
  python examples/Projects/city/generate_city_assets.py --kits ../kits

The --kits copy is only needed when refreshing the committed source parts.
Afterwards, rebuild with:
  examples/fury merge examples/Projects/city/city.merge.json examples/Projects/city/city_static.bin
"""

import argparse
import importlib.util
import json
import math
from pathlib import Path
import shutil
import struct

CITY_DIR = Path(__file__).resolve().parent
REPO_ROOT = CITY_DIR.parents[2]
TILE = 600
BASE_Y = 600
SURFACE_Y = 612
CITY_LIMIT = 3300

ROAD_LINES = (-4, 0, 4)
GRID_MIN, GRID_MAX = -4, 4
DIRS = {"N": (0, -1), "S": (0, 1), "E": (1, 0), "W": (-1, 0)}
ROAD_LOCAL_OPENS = {
    "road-straight": ((1, 0), (-1, 0)),
    "road-crossroad": ((1, 0), (-1, 0), (0, 1), (0, -1)),
    "road-intersection": ((1, 0), (-1, 0), (0, 1)),
    "road-bend": ((-1, 0), (0, 1)),
    "road-end": ((1, 0),),
}

ROAD_PARTS = (
    "road-straight", "road-crossroad", "road-intersection", "road-bend", "road-end",
    "tile-low", "light-square-double", "traffic-light", "road-sign-stop",
    "road-sign-street",
)
COMMERCIAL_PARTS = (
    "building-a", "building-c", "building-d", "building-e", "building-f",
    "building-g", "building-h", "building-skyscraper-a", "detail-awning",
    "detail-parasol-a", "detail-parasol-b",
)
INDUSTRIAL_PARTS = (
    "building-a", "building-m", "chimney-medium", "shipping-container-a",
    "shipping-container-b", "water-tower",
)
MINI_PARTS = ("character-male-a", "character-female-b")
PET_PARTS = ("animal-dog", "animal-cat")
HUMAN_CLIPS = ("idle", "walk", "run")

KITS = {
    "roads": ("kenney_city-kit-roads", ROAD_PARTS),
    "commercial": ("kenney_city-kit-commercial_2.1", COMMERCIAL_PARTS),
    "industrial": ("kenney_city-kit-industrial_2.0", INDUSTRIAL_PARTS),
    "mini": ("kenney_mini-characters", MINI_PARTS),
    "pets": ("kenney_cube-pets_1.0", PET_PARTS),
}

PLAZA_CENTER = (1200.0, 1200.0)
CHIMNEY_SCALE = 1.3
CHIMNEY_LOT = (-900.0, 340.0, -340.0, 920.0)
LAMP_SPECS = (
    (-270.0, -1200.0, 0), (-1200.0, -270.0, 90), (-1200.0, 270.0, 90),
    (1200.0, -270.0, 90), (270.0, 1200.0, 0), (1200.0, 270.0, 90),
    (2130.0, 1200.0, 0), (1200.0, 2130.0, 90), (-2130.0, 1800.0, 0),
)
CHARACTER_POSITIONS = {
    "MiniMaleA": (880.0, 612.0, 1030.0),
    "MiniFemaleB": (1520.0, 612.0, 1060.0),
    "CubeDog": (960.0, 612.0, 1480.0),
    "CubeCat": (1480.0, 612.0, 1510.0),
    "CubeHuman": (1200.0, 612.0, 800.0),
}
STREET_LIGHT_POSITIONS = [(x, SURFACE_Y + 330.0, z) for x, z, _ in LAMP_SPECS]


def _read_glb_json(path):
    data = Path(path).read_bytes()
    if data[:4] != b"glTF":
        raise ValueError("not a GLB file: %s" % path)
    length = struct.unpack_from("<I", data, 8)[0]
    offset = 12
    while offset + 8 <= length:
        chunk_len, chunk_type = struct.unpack_from("<II", data, offset)
        if chunk_type == 0x4E4F534A:
            return json.loads(data[offset + 8:offset + 8 + chunk_len].decode("utf-8"))
        offset += 8 + chunk_len
    raise ValueError("GLB JSON chunk missing: %s" % path)


def _mat_mul(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]


def _node_matrix(node):
    if "matrix" in node:
        m = node["matrix"]
        return [[m[c * 4 + r] for c in range(4)] for r in range(4)]
    tx, ty, tz = node.get("translation", (0.0, 0.0, 0.0))
    qx, qy, qz, qw = node.get("rotation", (0.0, 0.0, 0.0, 1.0))
    sx, sy, sz = node.get("scale", (1.0, 1.0, 1.0))
    r = (
        (1 - 2 * (qy * qy + qz * qz), 2 * (qx * qy - qz * qw), 2 * (qx * qz + qy * qw)),
        (2 * (qx * qy + qz * qw), 1 - 2 * (qx * qx + qz * qz), 2 * (qy * qz - qx * qw)),
        (2 * (qx * qz - qy * qw), 2 * (qy * qz + qx * qw), 1 - 2 * (qx * qx + qy * qy)),
    )
    m = [[r[i][0] * sx, r[i][1] * sy, r[i][2] * sz, 0.0] for i in range(3)]
    m[0][3], m[1][3], m[2][3] = tx, ty, tz
    m.append([0.0, 0.0, 0.0, 1.0])
    return m


def _mat_point(m, p):
    return [sum(m[r][c] * p[c] for c in range(3)) + m[r][3] for r in range(3)]


_AABB_CACHE = {}


def local_aabb_m(file_rel):
    """Local AABB of a Parts GLB in glTF meters."""
    if file_rel in _AABB_CACHE:
        return _AABB_CACHE[file_rel]
    doc = _read_glb_json(CITY_DIR / "Parts" / (file_rel + ".glb"))
    nodes = doc["nodes"]
    lo = [float("inf")] * 3
    hi = [float("-inf")] * 3
    identity = [[1.0 if r == c else 0.0 for c in range(4)] for r in range(4)]

    def visit(index, parent):
        node = nodes[index]
        world = _mat_mul(parent, _node_matrix(node))
        if "mesh" in node:
            for prim in doc["meshes"][node["mesh"]]["primitives"]:
                acc = doc["accessors"][prim["attributes"]["POSITION"]]
                mn, mx = acc["min"], acc["max"]
                for cx in (mn[0], mx[0]):
                    for cy in (mn[1], mx[1]):
                        for cz in (mn[2], mx[2]):
                            p = _mat_point(world, (cx, cy, cz))
                            for i in range(3):
                                lo[i] = min(lo[i], p[i])
                                hi[i] = max(hi[i], p[i])
        for child in node.get("children", ()):
            visit(child, world)

    scene = doc["scenes"][doc.get("scene", 0)]
    for root_index in scene["nodes"]:
        visit(root_index, identity)
    _AABB_CACHE[file_rel] = (tuple(lo), tuple(hi))
    return _AABB_CACHE[file_rel]


def _rot_vec(v, yaw):
    t = math.radians(yaw)
    c, s = round(math.cos(t)), round(math.sin(t))
    return (int(round(c * v[0] + s * v[1])), int(round(-s * v[0] + c * v[1])))


def pick_road(neighbor_dirs):
    """Return (road part name, yaw) for a set of connected neighbor directions."""
    conn = set(neighbor_dirs)
    if len(conn) == 4:
        return "road-crossroad", 0
    if len(conn) == 2:
        a, b = [DIRS[d] for d in conn]
        opposite = a[0] == -b[0] and a[1] == -b[1]
        want = "road-straight" if opposite else "road-bend"
    elif len(conn) == 3:
        want = "road-intersection"
    elif len(conn) == 1:
        want = "road-end"
    else:
        raise ValueError("a road tile needs 1..4 neighbors, got %r" % (neighbor_dirs,))
    target = {DIRS[d] for d in conn}
    for yaw in (0, 90, 180, 270):
        if {_rot_vec(v, yaw) for v in ROAD_LOCAL_OPENS[want]} == target:
            return want, yaw
    raise ValueError("no yaw for connectivity %r" % (neighbor_dirs,))


def part_entry_cm(file, group, x, z, yaw=0, scale=1.0, y=BASE_Y):
    """Manifest entry with position in world centimetres."""
    entry = {
        "file": "Parts/" + file + ".glb",
        "group": group,
        "position": [round(x, 3), round(y, 3), round(z, 3)],
    }
    if yaw:
        entry["rotation"] = [yaw, 0, 0]
    if scale != 1.0:
        entry["scale"] = scale
    return entry


def part_entry_tile(file, group, ix, iz, yaw=0, scale=1.0, y=BASE_Y):
    """Manifest entry from integer road-grid tile coordinates."""
    return part_entry_cm(file, group, ix * TILE, iz * TILE, yaw=yaw, scale=scale, y=y)


def _world_aabb(file, pos, yaw, scale):
    lo, hi = local_aabb_m(file)
    unit = TILE * scale
    lcx = (lo[0] + hi[0]) * 0.5 * unit
    lcz = (lo[2] + hi[2]) * 0.5 * unit
    lhx = (hi[0] - lo[0]) * 0.5 * unit
    lhz = (hi[2] - lo[2]) * 0.5 * unit
    t = math.radians(yaw)
    c, s = math.cos(t), math.sin(t)
    ox, oz = c * lcx + s * lcz, -s * lcx + c * lcz
    wx = abs(c) * lhx + abs(s) * lhz
    wz = abs(s) * lhx + abs(c) * lhz
    return (pos[0] + ox - wx, pos[1] + lo[1] * unit, pos[2] + oz - wz,
            pos[0] + ox + wx, pos[1] + hi[1] * unit, pos[2] + oz + wz)


def _chimney_mouth():
    cx = (CHIMNEY_LOT[0] + CHIMNEY_LOT[2]) * 0.5
    cz = (CHIMNEY_LOT[1] + CHIMNEY_LOT[3]) * 0.5
    lo, hi = local_aabb_m("industrial/chimney-medium")
    unit = TILE * CHIMNEY_SCALE
    py = SURFACE_Y - lo[1] * unit
    mouth_y = py + hi[1] * unit
    return (round(cx, 3), round(mouth_y, 3), round(cz, 3))


SMOKE_EMITTER_POSITION = _chimney_mouth()


def _block_bounds():
    """Pavement bounds (x0, z0, x1, z1) of the four blocks inside the ring grid."""
    ranges = [(lo * TILE + TILE // 2, hi * TILE - TILE // 2)
              for lo, hi in zip(ROAD_LINES[:-1], ROAD_LINES[1:])]
    return {
        "NW": (ranges[0][0], ranges[0][0], ranges[0][1], ranges[0][1]),
        "NE": (ranges[1][0], ranges[0][0], ranges[1][1], ranges[0][1]),
        "SW": (ranges[0][0], ranges[1][0], ranges[0][1], ranges[1][1]),
        "SE": (ranges[1][0], ranges[1][0], ranges[1][1], ranges[1][1]),
    }


def _quad_lots(block):
    x0, z0, x1, z1 = block
    mx, mz = (x0 + x1) * 0.5, (z0 + z1) * 0.5
    a, b, c, d = x0 + 40.0, z0 + 40.0, x1 - 40.0, z1 - 40.0
    g = 60.0
    return [
        (a, b, mx - g, mz - g), (mx + g, b, c, mz - g),
        (a, mz + g, mx - g, d), (mx + g, mz + g, c, d),
    ]


def build_city_layout():
    """Build manifest entries plus lot and placement metadata in cm."""
    parts = []
    lots = []
    blocks = _block_bounds()

    def add_cm(file, group, x, z, yaw=0, scale=1.0, y=BASE_Y):
        entry = part_entry_cm(file, group, x, z, yaw=yaw, scale=scale, y=y)
        parts.append(entry)
        return len(parts) - 1, _world_aabb(file, entry["position"], yaw, scale)

    def add_tile(file, group, ix, iz, yaw=0, scale=1.0, y=BASE_Y):
        entry = part_entry_tile(file, group, ix, iz, yaw=yaw, scale=scale, y=y)
        parts.append(entry)
        return len(parts) - 1, _world_aabb(file, entry["position"], yaw, scale)

    def place_centered(file, group, cx, cz, yaw=0, scale=1.0, y=SURFACE_Y, lot=None):
        lo, hi = local_aabb_m(file)
        unit = TILE * scale
        lcx = (lo[0] + hi[0]) * 0.5 * unit
        lcz = (lo[2] + hi[2]) * 0.5 * unit
        t = math.radians(yaw)
        ox = math.cos(t) * lcx + math.sin(t) * lcz
        oz = -math.sin(t) * lcx + math.cos(t) * lcz
        py = y - lo[1] * unit
        idx, wb = add_cm(file, group, cx - ox, cz - oz, yaw=yaw, scale=scale, y=py)
        if lot is not None:
            if not (wb[0] >= lot[0] - 0.5 and wb[3] <= lot[2] + 0.5
                    and wb[2] >= lot[1] - 0.5 and wb[5] <= lot[3] + 0.5):
                raise ValueError("part %s does not fit lot %r" % (file, lot))
            lots.append({"file": file, "rect": list(lot), "index": idx})
        return idx, wb

    def place_in_lot(file, group, lot, yaw, scale):
        return place_centered(file, group, (lot[0] + lot[2]) * 0.5, (lot[1] + lot[3]) * 0.5,
                              yaw=yaw, scale=scale, lot=lot)

    # Closed perimeter ring plus two central avenues; every road open edge meets a road.
    road_tiles = {(x, z) for x in range(GRID_MIN, GRID_MAX + 1) for z in range(GRID_MIN, GRID_MAX + 1)
                  if x in ROAD_LINES or z in ROAD_LINES}
    for x, z in sorted(road_tiles, key=lambda t: (t[1], t[0])):
        conn = [d for d, (dx, dz) in DIRS.items() if (x + dx, z + dz) in road_tiles]
        part, yaw = pick_road(conn)
        add_tile("roads/" + part, "Roads", x, z, yaw=yaw)

    for (x0, z0, x1, z1) in blocks.values():
        for ix in range(int((x0 + TILE / 2) // TILE), int((x1 - TILE / 2) // TILE) + 1):
            for iz in range(int((z0 + TILE / 2) // TILE), int((z1 - TILE / 2) // TILE) + 1):
                add_tile("roads/tile-low", "Pavement", ix, iz)

    # Shopfronts sit on local -Z; yaws face each lot outward to a street-fronting block edge.
    commercial_nw = (
        ("commercial/building-a", 0, 1.0),
        ("commercial/building-e", 0, 0.72),
        ("commercial/building-c", 90, 0.92),
        ("commercial/building-f", 270, 0.88),
    )
    commercial_ne = (
        ("commercial/building-h", 90, 0.95),
        ("commercial/building-g", 0, 0.9),
        ("commercial/building-d", 90, 0.95),
        ("commercial/building-skyscraper-a", 270, 0.72),
    )
    for specs, block_key in ((commercial_nw, "NW"), (commercial_ne, "NE")):
        for (file, yaw, scale), lot in zip(specs, _quad_lots(blocks[block_key])):
            place_in_lot(file, "BuildingsCommercial", lot, yaw, scale)

    industrial_lots = (
        ("industrial/building-a", (-2060.0, 340.0, -960.0, 1200.0), 0, 0.78),
        ("industrial/building-m", (-2060.0, 1260.0, -960.0, 2060.0), 90, 0.78),
        ("industrial/chimney-medium", CHIMNEY_LOT, 0, CHIMNEY_SCALE),
        ("industrial/water-tower", (-900.0, 980.0, -340.0, 1520.0), 0, 0.85),
    )
    for file, lot, yaw, scale in industrial_lots:
        place_in_lot(file, "BuildingsIndustrial", lot, yaw, scale)

    for file, lot in (
        ("industrial/shipping-container-a", (-905.0, 1580.0, -675.0, 2070.0)),
        ("industrial/shipping-container-b", (-575.0, 1580.0, -345.0, 2070.0)),
    ):
        place_in_lot(file, "BuildingsIndustrial", lot, 0, 0.88)

    for x, z, yaw in LAMP_SPECS:
        place_centered("roads/light-square-double", "StreetProps", x, z, yaw=yaw, y=SURFACE_Y)

    for sx in (-1, 1):
        for sz in (-1, 1):
            place_centered("roads/traffic-light", "StreetProps", sx * 272.0, sz * 272.0,
                           yaw=90 if sx > 0 else 270, scale=0.9, y=SURFACE_Y)

    place_centered("roads/road-sign-stop", "StreetProps", -170.0, -2670.0, yaw=90, y=SURFACE_Y)
    place_centered("roads/road-sign-stop", "StreetProps", 2670.0, -170.0, yaw=0, y=SURFACE_Y)
    place_centered("roads/road-sign-street", "StreetProps", -360.0, 360.0, yaw=0, y=SURFACE_Y)

    parasols = (
        ("commercial/detail-parasol-a", 440.0, 440.0, 0),
        ("commercial/detail-parasol-b", 1960.0, 440.0, 90),
        ("commercial/detail-parasol-a", 440.0, 1960.0, 180),
        ("commercial/detail-parasol-b", 1960.0, 1960.0, 270),
    )
    for file, x, z, yaw in parasols:
        place_centered(file, "StreetProps", x, z, yaw=yaw, scale=1.1, y=SURFACE_Y)
    for x in (400.0, 2000.0):
        place_centered("commercial/detail-awning", "StreetProps", x, 1180.0, yaw=90, scale=1.2, y=SURFACE_Y)

    manifest = {"name": "CityStatic", "scale": TILE, "parts": parts}
    return {
        "manifest": manifest,
        "lots": lots,
        "blocks": blocks,
        "plaza_center": PLAZA_CENTER,
        "smoke_emitter": SMOKE_EMITTER_POSITION,
        "characters": CHARACTER_POSITIONS,
        "street_lights": STREET_LIGHT_POSITIONS,
    }


def copy_parts(kits_root):
    for short, (kit, parts) in KITS.items():
        source = kits_root / kit / "Models" / "GLB format"
        dest = CITY_DIR / "Parts" / short
        dest.mkdir(parents=True, exist_ok=True)
        for part in parts:
            shutil.copy2(source / (part + ".glb"), dest / (part + ".glb"))
        (dest / "Textures").mkdir(exist_ok=True)
        shutil.copy2(source / "Textures" / "colormap.png", dest / "Textures" / "colormap.png")
        license_dest = CITY_DIR / "Parts" / "LICENSES"
        license_dest.mkdir(exist_ok=True)
        shutil.copy2(kits_root / kit / "License.txt", license_dest / (short + ".txt"))

    human_source = kits_root / "kenney_animated-characters-protagonists"
    human_dest = CITY_DIR / "Parts" / "cube-human"
    (human_dest / "Animations").mkdir(parents=True, exist_ok=True)
    shutil.copy2(human_source / "Models" / "GLB format" / "character-medium.glb",
                 human_dest / "character-medium.glb")
    for clip in HUMAN_CLIPS:
        shutil.copy2(human_source / "Animations" / "GLB format" / (clip + ".glb"),
                     human_dest / "Animations" / (clip + ".glb"))
    shutil.copy2(human_source / "Skins" / "adventurer.png", human_dest / "adventurer.png")
    shutil.copy2(human_source / "License.txt", CITY_DIR / "Parts" / "LICENSES" / "cube-human.txt")


def make_manifest():
    layout = build_city_layout()
    manifest = layout["manifest"]
    path = CITY_DIR / "city.merge.json"
    path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print("[city] wrote %s (%d parts, %d lots)" % (path, len(manifest["parts"]), len(layout["lots"])))
    print("[city] plaza center %r, smoke mouth %r, %d street lights"
          % (layout["plaza_center"], layout["smoke_emitter"], len(layout["street_lights"])))


def load_terrain_tool():
    path = REPO_ROOT / "tools" / "gen_terrain_assets.py"
    spec = importlib.util.spec_from_file_location("fury_gen_terrain", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def generate_terrain():
    spec = importlib.util.spec_from_file_location("city_terrain", CITY_DIR / "city_terrain.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    summary = module.generate(
        CITY_DIR / "Terrain", load_terrain_tool, ocean_dir=CITY_DIR.parent / "ocean")
    coast = summary["coastRadius"]
    print("[city] wrote island terrain to %s (coast %.0f/%.0f/%.0f cm)"
          % (summary["out_dir"], coast["min"], coast["mean"], coast["max"]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kits", type=Path, help="Kenney kit root; refreshes the committed Parts directory")
    parser.add_argument("--skip-terrain", action="store_true")
    args = parser.parse_args()
    if args.kits:
        copy_parts(args.kits.resolve())
    make_manifest()
    if not args.skip_terrain:
        generate_terrain()


if __name__ == "__main__":
    main()
