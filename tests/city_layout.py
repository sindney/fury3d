#!/usr/bin/env python3
"""Validate the Kenney city static layout against measured GLB geometry (stdlib only).

Run from the repository root:
  python -I tests/city_layout.py
"""

import importlib.util
import json
import math
from pathlib import Path
import struct
import unittest

REPO_ROOT = Path(__file__).resolve().parents[1]
CITY_DIR = REPO_ROOT / "examples" / "Projects" / "city"
GEN_PATH = CITY_DIR / "generate_city_assets.py"
TILE = 600.0
BASE_Y = 600.0
SURFACE_Y = 612.0

REQUIRED_GROUPS = {
    "Roads", "Pavement", "BuildingsCommercial", "BuildingsIndustrial", "StreetProps",
}
ROAD_NAMES = ("road-straight", "road-crossroad", "road-intersection", "road-bend", "road-end")
DIR_VECTORS = {"N": (0, -1), "S": (0, 1), "E": (1, 0), "W": (-1, 0)}
EDGE_DEFS = (("-x", (-1, 0)), ("+x", (1, 0)), ("-z", (0, -1)), ("+z", (0, 1)))


def load_generator():
    spec = importlib.util.spec_from_file_location("city_asset_generator", GEN_PATH)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def mat_mul(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]


def node_matrix(node):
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
    return [
        [r[0][0] * sx, r[0][1] * sy, r[0][2] * sz, tx],
        [r[1][0] * sx, r[1][1] * sy, r[1][2] * sz, ty],
        [r[2][0] * sx, r[2][1] * sy, r[2][2] * sz, tz],
        [0.0, 0.0, 0.0, 1.0],
    ]


class GlbGeometry:
    """Parsed GLB vertex positions (in local cm) and triangle indices."""

    def __init__(self, path):
        data = Path(path).read_bytes()
        length = struct.unpack_from("<I", data, 8)[0]
        offset = 12
        doc = None
        bin_chunk = b""
        while offset + 8 <= length:
            size, kind = struct.unpack_from("<II", data, offset)
            chunk = data[offset + 8:offset + 8 + size]
            if kind == 0x4E4F534A:
                doc = json.loads(chunk.decode("utf-8"))
            elif kind == 0x004E4942:
                bin_chunk = chunk
            offset += 8 + size
        self.doc = doc
        self.verts = []
        self.tris = []
        nodes = doc["nodes"]
        identity = [[1.0 if r == c else 0.0 for c in range(4)] for r in range(4)]

        def accessor_values(index):
            acc = doc["accessors"][index]
            view = doc["bufferViews"][acc["bufferView"]]
            base = view.get("byteOffset", 0) + acc.get("byteOffset", 0)
            comp_fmt, comp_size = {5126: ("f", 4), 5125: ("I", 4), 5123: ("H", 2), 5121: ("B", 1)}[acc["componentType"]]
            ncomp = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[acc["type"]]
            stride = view.get("byteStride", ncomp * comp_size)
            return [
                struct.unpack_from("<" + comp_fmt * ncomp, bin_chunk, base + i * stride)
                for i in range(acc["count"])
            ]

        def visit(index, parent):
            node = nodes[index]
            world = mat_mul(parent, node_matrix(node))
            if "mesh" in node:
                for prim in doc["meshes"][node["mesh"]]["primitives"]:
                    positions = accessor_values(prim["attributes"]["POSITION"])
                    start = len(self.verts)
                    for p in positions:
                        x = world[0][0] * p[0] + world[0][1] * p[1] + world[0][2] * p[2] + world[0][3]
                        y = world[1][0] * p[0] + world[1][1] * p[1] + world[1][2] * p[2] + world[1][3]
                        z = world[2][0] * p[0] + world[2][1] * p[1] + world[2][2] * p[2] + world[2][3]
                        self.verts.append((x * TILE, y * TILE, z * TILE))
                    if "indices" in prim:
                        indices = [row[0] for row in accessor_values(prim["indices"])]
                    else:
                        indices = list(range(len(positions)))
                    for i in range(0, len(indices) - 2, 3):
                        self.tris.append((start + indices[i], start + indices[i + 1], start + indices[i + 2]))
            for child in node.get("children", ()):
                visit(child, world)

        for root in doc["scenes"][doc.get("scene", 0)]["nodes"]:
            visit(root, identity)


_MESH_CACHE = {}


def mesh_for(file_entry):
    if file_entry not in _MESH_CACHE:
        _MESH_CACHE[file_entry] = GlbGeometry(CITY_DIR / file_entry)
    return _MESH_CACHE[file_entry]


def quat_rotate_y(v, yaw_deg):
    """Rotate by yaw around Y using MathUtil.EulerRadToQuat convention."""
    half = math.radians(yaw_deg) * 0.5
    qx, qy, qz, qw = 0.0, math.sin(half), 0.0, math.cos(half)
    vx, vy, vz = v
    cx1 = qy * vz - qz * vy + qw * vx
    cy1 = qz * vx - qx * vz + qw * vy
    cz1 = qx * vy - qy * vx + qw * vz
    rx = vx + 2.0 * (qy * cz1 - qz * cy1)
    ry = vy + 2.0 * (qz * cx1 - qx * cz1)
    rz = vz + 2.0 * (qx * cy1 - qy * cx1)
    return rx, ry, rz


def entry_transform(file_entry, manifest_scale, position, yaw, scale):
    mesh = mesh_for(file_entry)
    unit = manifest_scale * scale
    out = []
    for x, y, z in mesh.verts:
        # mesh.verts are already multiplied by TILE, undo for generic unit scale
        rx, ry, rz = quat_rotate_y((x / TILE * unit, y / TILE * unit, z / TILE * unit), yaw)
        out.append((rx + position[0], ry + position[1], rz + position[2]))
    return out


def world_aabb_of_entry(entry, manifest_scale):
    yaw = entry.get("rotation", [0, 0, 0])[0]
    scale = entry.get("scale", 1.0)
    verts = entry_transform(entry["file"], manifest_scale, entry["position"], yaw, scale)
    xs = [p[0] for p in verts]
    ys = [p[1] for p in verts]
    zs = [p[2] for p in verts]
    return (min(xs), min(ys), min(zs), max(xs), max(ys), max(zs))


def local_height_at(mesh, px, pz):
    verts = mesh.verts
    best = None
    for a, b, c in mesh.tris:
        va, vb, vc = verts[a], verts[b], verts[c]
        den = (vb[2] - vc[2]) * (va[0] - vc[0]) + (vc[0] - vb[0]) * (va[2] - vc[2])
        if abs(den) < 1e-6:
            continue
        l1 = ((vb[2] - vc[2]) * (px - vc[0]) + (vc[0] - vb[0]) * (pz - vc[2])) / den
        l2 = ((vc[2] - va[2]) * (px - vc[0]) + (va[0] - vc[0]) * (pz - vc[2])) / den
        l3 = 1.0 - l1 - l2
        if l1 >= -1e-4 and l2 >= -1e-4 and l3 >= -1e-4:
            h = l1 * va[1] + l2 * vb[1] + l3 * vc[1]
            if best is None or h > best:
                best = h
    return best


def local_open_dirs(mesh):
    """Measure open road edges from boundary cross-section heights at 600 cm tile scale."""
    lo_x, hi_x = min(p[0] for p in mesh.verts), max(p[0] for p in mesh.verts)
    lo_z, hi_z = min(p[2] for p in mesh.verts), max(p[2] for p in mesh.verts)
    opens = []
    for name, (dx, dz) in EDGE_DEFS:
        samples = []
        for t in (-150.0, -75.0, 0.0, 75.0, 150.0):
            if dx == -1:
                px, pz = lo_x + 3.0, (lo_z + hi_z) * 0.5 + t
            elif dx == 1:
                px, pz = hi_x - 3.0, (lo_z + hi_z) * 0.5 + t
            elif dz == -1:
                px, pz = (lo_x + hi_x) * 0.5 + t, lo_z + 3.0
            else:
                px, pz = (lo_x + hi_x) * 0.5 + t, hi_z - 3.0
            h = local_height_at(mesh, px, pz)
            samples.append(h)
        # Asphalt sits at half the 12 cm sidewalk height; closed curbs are at 12 cm or off-curve.
        if all(h is not None and 4.0 <= h <= 8.0 for h in samples):
            opens.append((dx, dz))
    return set(opens)


def aabb_overlap_2d(a, b, tol=1e-3):
    return a[0] < b[3] - tol and a[3] > b[0] + tol and a[2] < b[5] - tol and a[5] > b[2] + tol


def aabb_gap_2d(a, b):
    dx = max(a[0] - b[3], b[0] - a[3], 0.0)
    dz = max(a[2] - b[5], b[2] - a[5], 0.0)
    return math.hypot(dx, dz)


def point_aabb_distance(px, pz, aabb):
    dx = max(aabb[0] - px, 0.0, px - aabb[3])
    dz = max(aabb[2] - pz, 0.0, pz - aabb[5])
    return math.hypot(dx, dz)


class CityLayoutTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.gen = load_generator()
        cls.layout = cls.gen.build_city_layout()
        cls.manifest = json.loads((CITY_DIR / "city.merge.json").read_text(encoding="utf-8"))
        cls.parts = cls.manifest["parts"]
        cls.unit_scale = cls.manifest["scale"]
        cls.aabbs = [world_aabb_of_entry(e, cls.unit_scale) for e in cls.parts]
        cls.roads = [i for i, e in enumerate(cls.parts) if e["group"] == "Roads"]
        cls.pavement = [i for i, e in enumerate(cls.parts) if e["group"] == "Pavement"]
        cls.bldgs = [i for i, e in enumerate(cls.parts) if e["group"] in ("BuildingsCommercial", "BuildingsIndustrial")]
        cls.props = [i for i, e in enumerate(cls.parts) if e["group"] == "StreetProps"]
        cls.road_tiles = {}
        for i in cls.roads:
            p = cls.parts[i]["position"]
            cls.road_tiles[(int(round(p[0] / TILE)), int(round(p[2] / TILE)))] = i

    def surface_height_at(self, wx, wz):
        best = None
        for idx in self.roads + self.pavement:
            aabb = self.aabbs[idx]
            if not (aabb[0] <= wx <= aabb[3] and aabb[2] <= wz <= aabb[5]):
                continue
            entry = self.parts[idx]
            self.assertAlmostEqual(entry.get("scale", 1.0), 1.0, places=6)
            yaw = entry.get("rotation", [0, 0, 0])[0]
            lx, lz = quat_rotate_y((wx - entry["position"][0], 0.0, wz - entry["position"][2]), -yaw)[0::2]
            h = local_height_at(mesh_for(entry["file"]), lx, lz)
            if h is not None:
                wy = entry["position"][1] + h
                if best is None or wy > best:
                    best = wy
        return best

    def test_manifest_matches_generator_and_groups(self):
        self.assertEqual(self.manifest, self.layout["manifest"])
        self.assertEqual(self.manifest["name"], "CityStatic")
        self.assertEqual(self.unit_scale, 600)
        groups = {e["group"] for e in self.parts}
        self.assertEqual(groups, REQUIRED_GROUPS)
        for group in REQUIRED_GROUPS:
            self.assertTrue(any(e["group"] == group for e in self.parts), group)

    def test_explicit_cm_and_tile_helpers(self):
        cm_entry = self.gen.part_entry_cm("roads/road-straight", "Roads", 3.0, -7.0)
        self.assertEqual(cm_entry["position"], [3.0, 600, -7.0])
        tile_entry = self.gen.part_entry_tile("roads/road-straight", "Roads", 3, -7)
        self.assertEqual(tile_entry["position"], [1800, 600, -4200])
        source = GEN_PATH.read_text(encoding="utf-8")
        self.assertNotIn("abs(x) <= 20", source)
        self.assertIn("def add_cm(", source)
        self.assertIn("def add_tile(", source)

    def test_road_local_open_dirs_match_glb_and_pick_road(self):
        local_opens = {}
        for name in ROAD_NAMES:
            mesh = mesh_for("Parts/roads/%s.glb" % name)
            measured = local_open_dirs(mesh)
            expected = {tuple(v) for v in self.gen.ROAD_LOCAL_OPENS[name]}
            self.assertEqual(measured, expected, name)
            local_opens[name] = measured

        # All 3-way T junctions: open arms must match measured rotated GLB openings.
        all_dirs = set(DIR_VECTORS)
        for missing in sorted(all_dirs):
            conn = all_dirs - {missing}
            name, yaw = self.gen.pick_road(conn)
            self.assertEqual(name, "road-intersection")
            opened = {self._rot_vec_local(u, yaw) for u in local_opens[name]}
            self.assertEqual(opened, {DIR_VECTORS[d] for d in conn})

        # Straight pieces: E-W at yaw 0, N-S at yaw 90; lane markings follow axis.
        self.assertEqual(self.gen.pick_road(("E", "W")), ("road-straight", 0))
        self.assertEqual(self.gen.pick_road(("N", "S")), ("road-straight", 90))

        # Crossroad, bends, and road-end caps select matching open sets.
        self.assertEqual(self.gen.pick_road(("N", "S", "E", "W")), ("road-crossroad", 0))
        for neighbor in sorted(DIR_VECTORS):
            name, yaw = self.gen.pick_road((neighbor,))
            self.assertEqual(name, "road-end")
            opened = {self._rot_vec_local(u, yaw) for u in local_opens[name]}
            self.assertEqual(opened, {DIR_VECTORS[neighbor]})
        for pair in (("N", "E"), ("E", "S"), ("S", "W"), ("W", "N")):
            name, yaw = self.gen.pick_road(pair)
            self.assertEqual(name, "road-bend")
            opened = {self._rot_vec_local(u, yaw) for u in local_opens[name]}
            self.assertEqual(opened, {DIR_VECTORS[d] for d in pair})

    @staticmethod
    def _rot_vec_local(v, yaw):
        rx, _, rz = quat_rotate_y((float(v[0]), 0.0, float(v[1])), yaw)
        return int(round(rx)), int(round(rz))

    def test_road_grid_connectivity_and_curbs(self):
        self.assertEqual(len(self.roads), len(self.road_tiles), "duplicate road tiles")
        local_opens = {name: local_open_dirs(mesh_for("Parts/roads/%s.glb" % name)) for name in ROAD_NAMES}
        self.assertTrue(self.road_tiles)

        for tile, idx in sorted(self.road_tiles.items()):
            entry = self.parts[idx]
            x, y, z = entry["position"]
            self.assertAlmostEqual(x, tile[0] * TILE, places=3)
            self.assertAlmostEqual(z, tile[1] * TILE, places=3)
            self.assertAlmostEqual(y, BASE_Y, places=3)
            self.assertEqual(entry.get("scale", 1.0), 1.0)
            yaw = entry.get("rotation", [0, 0, 0])[0]
            name = Path(entry["file"]).stem

            neighbor_dirs = set()
            for d, (dx, dz) in DIR_VECTORS.items():
                if (tile[0] + dx, tile[1] + dz) in self.road_tiles:
                    neighbor_dirs.add(d)
            open_dirs = set()
            for u in local_opens[name]:
                rx, _, rz = quat_rotate_y((u[0] * TILE, 0.0, u[1] * TILE), yaw)
                for d, (dx, dz) in DIR_VECTORS.items():
                    if abs(rx - dx * TILE) < 1.0 and abs(rz - dz * TILE) < 1.0:
                        open_dirs.add(d)

            # Open road arms meet adjacent road tiles exactly; curbs never face asphalt.
            self.assertEqual(open_dirs, neighbor_dirs, "road %r open=%r neighbors=%r" % ((tile,), open_dirs, neighbor_dirs))

            # Part selection matches junction degree and turn kind.
            if len(neighbor_dirs) == 4:
                self.assertEqual(name, "road-crossroad")
            elif len(neighbor_dirs) == 3:
                self.assertEqual(name, "road-intersection")
            elif len(neighbor_dirs) == 2:
                a, b = [DIR_VECTORS[d] for d in neighbor_dirs]
                if a[0] == -b[0] and a[1] == -b[1]:
                    self.assertEqual(name, "road-straight")
                    expected_yaw = 0 if "E" in neighbor_dirs else 90
                    self.assertEqual(yaw % 360, expected_yaw)
                else:
                    self.assertEqual(name, "road-bend")
            else:
                self.fail("road tile %r has %d neighbors" % (tile, len(neighbor_dirs)))

        # Interior block tiles all carry tile-low pavement flush with road sidewalks.
        expected_pavement = {(x, z) for x in range(-3, 4) for z in range(-3, 4)
                             if x not in self.gen.ROAD_LINES and z not in self.gen.ROAD_LINES}
        found_pavement = set()
        for idx in self.pavement:
            entry = self.parts[idx]
            self.assertTrue(entry["file"].endswith("tile-low.glb"))
            p = entry["position"]
            found_pavement.add((int(round(p[0] / TILE)), int(round(p[2] / TILE))))
            self.assertAlmostEqual(p[0] % TILE, 0.0, places=3)
            self.assertAlmostEqual(p[2] % TILE, 0.0, places=3)
            self.assertAlmostEqual(p[1], BASE_Y, places=3)
            aabb = self.aabbs[idx]
            self.assertAlmostEqual(aabb[1], BASE_Y, places=2)
            self.assertAlmostEqual(aabb[4], SURFACE_Y, places=2)
        self.assertEqual(found_pavement, expected_pavement)

    def test_building_lots_separation_and_frontage(self):
        covered = set()
        rects = []
        for lot in self.layout["lots"]:
            idx = lot["index"]
            self.assertIn(idx, self.bldgs)
            self.assertNotIn(idx, covered)
            covered.add(idx)
            rect = lot["rect"]
            wb = self.aabbs[idx]
            # Lot lies on 612 cm pavement and contains the building AABB.
            for px in (rect[0] + 5.0, rect[2] - 5.0):
                for pz in (rect[1] + 5.0, rect[3] - 5.0):
                    h = self.surface_height_at(px, pz)
                    self.assertIsNotNone(h)
                    self.assertAlmostEqual(h, SURFACE_Y, delta=0.5)
            self.assertGreaterEqual(wb[0], rect[0] - 0.5)
            self.assertLessEqual(wb[3], rect[2] + 0.5)
            self.assertGreaterEqual(wb[2], rect[1] - 0.5)
            self.assertLessEqual(wb[5], rect[3] + 0.5)
            self.assertAlmostEqual(wb[1], SURFACE_Y, delta=0.2)
            rects.append(rect)
        self.assertEqual(covered, set(self.bldgs), "every building group entry needs its own lot")

        for i in range(len(rects)):
            for j in range(i + 1, len(rects)):
                a, b = rects[i], rects[j]
                dx = max(a[0] - b[2], b[0] - a[2], 0.0)
                dz = max(a[1] - b[3], b[1] - a[3], 0.0)
                self.assertGreaterEqual(math.hypot(dx, dz), 50.0, (a, b))

        for ii, i in enumerate(self.bldgs):
            for j in self.bldgs[ii + 1:]:
                gap = aabb_gap_2d(self.aabbs[i], self.aabbs[j])
                self.assertGreaterEqual(gap, 120.0, (self.parts[i]["file"], self.parts[j]["file"], gap))

        # Commercial frontage faces a road-fronting block edge with a clear sidewalk strip.
        blocks = self.layout["blocks"].values()
        for i in self.bldgs:
            if not self.parts[i]["file"].startswith("Parts/commercial/building"):
                continue
            wb = self.aabbs[i]
            cx, cz = (wb[0] + wb[3]) * 0.5, (wb[2] + wb[5]) * 0.5
            block = [b for b in blocks if b[0] <= cx <= b[2] and b[1] <= cz <= b[3]][0]
            yaw = self.parts[i].get("rotation", [0, 0, 0])[0]
            fx, fz = quat_rotate_y((0.0, 0.0, -1.0), yaw)[0::2]
            if abs(fx) > 0.5:
                if fx > 0:
                    front_face, edge = wb[3], block[2]
                    outside_x, outside_z = block[2] + 100.0, cz
                    strip = (front_face, wb[2], edge, wb[5])
                else:
                    front_face, edge = wb[0], block[0]
                    outside_x, outside_z = block[0] - 100.0, cz
                    strip = (edge, wb[2], front_face, wb[5])
            else:
                if fz > 0:
                    front_face, edge = wb[5], block[3]
                    outside_x, outside_z = cx, block[3] + 100.0
                    strip = (wb[0], front_face, wb[3], edge)
                else:
                    front_face, edge = wb[2], block[1]
                    outside_x, outside_z = cx, block[1] - 100.0
                    strip = (wb[0], edge, wb[3], front_face)
            setback = abs(edge - front_face)
            self.assertGreaterEqual(setback, 120.0, self.parts[i]["file"])
            self.assertLessEqual(setback, 320.0, self.parts[i]["file"])
            # Just outside the block edge is a road tile.
            over_road = any(self.aabbs[r][0] <= outside_x <= self.aabbs[r][3]
                            and self.aabbs[r][2] <= outside_z <= self.aabbs[r][5] for r in self.roads)
            self.assertTrue(over_road, "frontage of %s misses a road" % self.parts[i]["file"])
            for other in self.bldgs + self.props:
                if other != i:
                    strip_aabb = (strip[0], 0.0, strip[1], strip[2], 1.0, strip[3])
                    self.assertFalse(aabb_overlap_2d(strip_aabb, self.aabbs[other], tol=1.0),
                                     "front strip of %s blocked by %s" % (self.parts[i]["file"], self.parts[other]["file"]))

    def test_skyline_and_modest_landmark(self):
        files = [e["file"] for e in self.parts]
        self.assertFalse(any("skyscraper-b" in f or "skyscraper-d" in f for f in files))
        towers = [f for f in files if "building-skyscraper" in f]
        self.assertLessEqual(len(towers), 1)

        heights = []
        for i in self.bldgs:
            if "chimney" in self.parts[i]["file"]:
                continue
            heights.append(self.aabbs[i][4] - self.aabbs[i][1])
        heights.sort()
        median = heights[len(heights) // 2]
        self.assertLessEqual(max(heights), 1350.0)
        self.assertLess(max(heights) / median, 2.0)
        self.assertGreater(len(heights), 10)

    def test_site_bounds_and_no_3d_overlaps(self):
        limit = self.gen.CITY_LIMIT
        for i, aabb in enumerate(self.aabbs):
            self.assertGreaterEqual(aabb[0], -limit, self.parts[i])
            self.assertLessEqual(aabb[3], limit, self.parts[i])
            self.assertGreaterEqual(aabb[2], -limit, self.parts[i])
            self.assertLessEqual(aabb[5], limit, self.parts[i])
        # Overlap checks across non-road static entries (road tiles share faces only).
        check = [i for i in range(len(self.parts)) if self.parts[i]["group"] != "Roads"]
        for ii, i in enumerate(check):
            for j in check[ii + 1:]:
                a, b = self.aabbs[i], self.aabbs[j]
                overlap = all(a[k] < b[k + 3] - 0.05 and a[k + 3] > b[k] + 0.05 for k in range(3))
                self.assertFalse(overlap, "3D overlap: %r and %r" % (self.parts[i], self.parts[j]))

    def test_props_on_sidewalks_and_pavement(self):
        self.assertTrue(self.props)
        for i in self.props:
            aabb = self.aabbs[i]
            self.assertAlmostEqual(aabb[1], SURFACE_Y, delta=0.2, msg=self.parts[i]["file"])
            for fx in (0.15, 0.5, 0.85):
                for fz in (0.15, 0.5, 0.85):
                    px = aabb[0] + (aabb[3] - aabb[0]) * fx
                    pz = aabb[2] + (aabb[5] - aabb[2]) * fz
                    h = self.surface_height_at(px, pz)
                    self.assertIsNotNone(h, (self.parts[i], px, pz))
                    self.assertAlmostEqual(h, SURFACE_Y, delta=0.5, msg=self.parts[i]["file"])

    def test_plaza_smoke_characters_and_lights(self):
        gen = self.gen
        self.assertEqual(tuple(gen.PLAZA_CENTER), tuple(self.layout["plaza_center"]))
        self.assertEqual(tuple(gen.SMOKE_EMITTER_POSITION), tuple(self.layout["smoke_emitter"]))
        self.assertEqual(gen.CHARACTER_POSITIONS, self.layout["characters"])
        self.assertEqual([tuple(p) for p in gen.STREET_LIGHT_POSITIONS],
                         [tuple(p) for p in self.layout["street_lights"]])

        pcx, pcz = gen.PLAZA_CENTER
        self.assertAlmostEqual(self.surface_height_at(pcx, pcz), SURFACE_Y, delta=0.5)
        for i in self.bldgs + self.props:
            self.assertGreaterEqual(point_aabb_distance(pcx, pcz, self.aabbs[i]), 600.0,
                                    (self.parts[i]["file"], point_aabb_distance(pcx, pcz, self.aabbs[i])))

        # Smoke emitter sits at the chimney mouth center and rim height.
        chimneys = [i for i in self.bldgs if "chimney-medium" in self.parts[i]["file"]]
        self.assertEqual(len(chimneys), 1)
        ch = self.aabbs[chimneys[0]]
        sx, sy, sz = gen.SMOKE_EMITTER_POSITION
        self.assertAlmostEqual(sx, (ch[0] + ch[3]) * 0.5, delta=0.2)
        self.assertAlmostEqual(sz, (ch[2] + ch[5]) * 0.5, delta=0.2)
        self.assertAlmostEqual(sy, ch[4], delta=0.1)
        self.assertGreater(sy, 2000.0)

        # Character positions: clear of buildings/props, on pavement, spaced around plaza.
        expected_names = {"MiniMaleA", "MiniFemaleB", "CubeDog", "CubeCat", "CubeHuman"}
        self.assertEqual(set(gen.CHARACTER_POSITIONS), expected_names)
        positions = list(gen.CHARACTER_POSITIONS.values())
        for name, (x, y, z) in gen.CHARACTER_POSITIONS.items():
            self.assertAlmostEqual(y, SURFACE_Y, places=3)
            self.assertAlmostEqual(self.surface_height_at(x, z), SURFACE_Y, delta=0.5, msg=name)
            for i in self.bldgs + self.props:
                self.assertGreater(point_aabb_distance(x, z, self.aabbs[i]), 100.0, (name, self.parts[i]["file"]))
            dist_center = math.hypot(x - pcx, z - pcz)
            self.assertGreaterEqual(dist_center, 200.0)
            self.assertLessEqual(dist_center, 550.0)
        for i in range(len(positions)):
            for j in range(i + 1, len(positions)):
                dx = positions[i][0] - positions[j][0]
                dz = positions[i][2] - positions[j][2]
                self.assertGreaterEqual(math.hypot(dx, dz), 300.0)

        # Nine point lights align with nine static lamp posts on 612 cm sidewalks.
        self.assertEqual(len(gen.STREET_LIGHT_POSITIONS), 9)
        lamp_indices = [i for i in self.props if self.parts[i]["file"].endswith("light-square-double.glb")]
        self.assertEqual(len(lamp_indices), len(gen.STREET_LIGHT_POSITIONS))
        used = set()
        for lx, ly, lz in gen.STREET_LIGHT_POSITIONS:
            matches = [i for i in lamp_indices
                       if self.aabbs[i][0] - 1.0 <= lx <= self.aabbs[i][3] + 1.0
                       and self.aabbs[i][2] - 1.0 <= lz <= self.aabbs[i][5] + 1.0
                       and self.aabbs[i][1] <= ly <= self.aabbs[i][4]]
            self.assertEqual(len(matches), 1, (lx, ly, lz))
            used.add(matches[0])
        self.assertEqual(len(used), len(lamp_indices))


if __name__ == "__main__":
    unittest.main(verbosity=2)
