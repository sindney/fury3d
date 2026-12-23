#!/usr/bin/env python3
"""Exercise fury merge with modular static parts (stdlib only)."""

import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess

REPO = Path(__file__).resolve().parent.parent
EXAMPLES = REPO / "examples"
PARTS = EXAMPLES / "Projects" / "city" / "Parts"


def run(fury, *args):
    proc = subprocess.run([str(fury), *map(str, args)], cwd=EXAMPLES,
                          capture_output=True, text=True, timeout=180)
    if proc.returncode != 0:
        raise AssertionError("command failed (%d): %s\n%s%s" %
                             (proc.returncode, " ".join(map(str, args)), proc.stdout, proc.stderr))
    return proc


def read_glb(path):
    data = path.read_bytes()
    size = struct.unpack_from("<I", data, 12)[0]
    return json.loads(data[20:20 + size]), data[28 + size:]


def write_glb(path, model, binary):
    encoded = json.dumps(model, separators=(",", ":")).encode("utf-8")
    encoded += b" " * (-len(encoded) % 4)
    binary += b"\0" * (-len(binary) % 4)
    data = struct.pack("<III", 0x46546C67, 2, 28 + len(encoded) + len(binary))
    data += struct.pack("<II", len(encoded), 0x4E4F534A) + encoded
    data += struct.pack("<II", len(binary), 0x004E4942) + binary
    path.write_bytes(data)


def triangle_glb(path, with_colors):
    positions = [0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0]
    normals = [0.0, 0.0, 1.0] * 3
    colors = [1.0, 0.0, 0.0, 1.0] * 3
    indices = [0, 1, 2]
    chunks = [struct.pack("<9f", *positions), struct.pack("<9f", *normals)]
    attributes = {"POSITION": 0, "NORMAL": 1}
    views = [{"buffer": 0, "byteOffset": 0, "byteLength": 36},
             {"buffer": 0, "byteOffset": 36, "byteLength": 36}]
    accessors = [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
         "min": [0.0, 0.0, 0.0], "max": [1.0, 1.0, 0.0]},
        {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
    ]
    if with_colors:
        views.append({"buffer": 0, "byteOffset": 72, "byteLength": 48})
        accessors.append({"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"})
        chunks.append(struct.pack("<12f", *colors))
        attributes["COLOR_0"] = 2
    index_offset = sum(len(chunk) for chunk in chunks)
    chunks.append(struct.pack("<3H", *indices))
    views.append({"buffer": 0, "byteOffset": index_offset, "byteLength": 6})
    accessors.append({"bufferView": len(views) - 1, "componentType": 5123, "count": 3, "type": "SCALAR"})
    binary = b"".join(chunks)
    model = {
        "asset": {"version": "2.0", "generator": "static_merge_cli"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": "triangle", "mesh": 0}],
        "meshes": [{"name": "triangle", "primitives": [{
            "attributes": attributes, "indices": len(accessors) - 1, "material": 0, "mode": 4,
        }]}],
        "materials": [{"name": "plain", "pbrMetallicRoughness": {
            "baseColorFactor": [1.0, 1.0, 1.0, 1.0], "metallicFactor": 0.0, "roughnessFactor": 1.0,
        }}],
        "buffers": [{"byteLength": len(binary)}], "bufferViews": views, "accessors": accessors,
    }
    write_glb(path, model, binary)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fury", type=Path)
    parser.add_argument("--artifacts", type=Path, default=REPO / "test-artifacts" / "static-merge")
    args = parser.parse_args()
    fury = args.fury.resolve() if args.fury else (EXAMPLES / ("fury.exe" if (EXAMPLES / "fury.exe").exists() else "fury"))
    out = args.artifacts.resolve()
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    road = PARTS / "roads" / "road-straight.glb"
    building = PARTS / "industrial" / "building-a.glb"
    model, binary = read_glb(building)
    for image in model.get("images", []):
        image["uri"] = str((building.parent / image["uri"]).resolve())
    for material in model["materials"]:
        material["pbrMetallicRoughness"]["baseColorFactor"] = [0.5, 0.5, 0.5, 1.0]
    write_glb(out / "tinted.glb", model, binary)
    triangle_glb(out / "plain.glb", False)
    triangle_glb(out / "colored.glb", True)

    manifest = {
        "name": "MergeTest",
        "scale": 100,
        "parts": [
            {"file": str(road), "group": "Roads"},
            {"file": str(road), "group": "Roads", "position": [100, 0, 0], "rotation": [90, 0, 0]},
            {"file": str(building), "group": "Buildings", "position": [500, 0, 0]},
            {"file": str(out / "tinted.glb"), "group": "Buildings", "position": [1000, 0, 0]},
            {"file": str(out / "plain.glb"), "group": "Colors"},
            {"file": str(out / "colored.glb"), "group": "Colors"},
        ],
    }
    manifest_path = out / "merge.json"
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    result = run(fury, "merge", manifest_path, out / "merged.bin")
    assert "6 part(s) -> 3 group(s)" in result.stdout, result.stdout
    run(fury, "info", out / "merged.bin")
    run(fury, "convert", "scene", out / "merged.bin", out / "merged.json")
    scene = json.loads((out / "merged.json").read_text())

    meshes = {mesh["name"]: mesh for mesh in scene["meshes"]}
    assert set(meshes) == {"Roads", "Buildings", "Colors"}
    assert len(meshes["Roads"]["positions"]) // 3 == 144
    assert meshes["Roads"]["positions"][216:219] != meshes["Roads"]["positions"][0:3]
    assert len(meshes["Roads"]["submeshes"]) == 1
    assert len(meshes["Roads"]["submeshes"][0]) // 3 == 88
    assert len(meshes["Buildings"]["submeshes"]) == 4
    assert all(len(submesh) > 0 for submesh in meshes["Buildings"]["submeshes"])
    colors = meshes["Colors"]["colors"]
    assert len(colors) == 24
    assert colors[:12] == [1.0] * 12, colors[:12]
    assert colors[12:] == [1.0, 0.0, 0.0, 1.0] * 3, colors[12:]

    names = [material["name"] for material in scene["materials"]]
    assert len(names) == 6 and len(set(names)) == 6, names
    assert not any("MergeTest_MergeTest" in name for name in names), names
    assert len(scene["textures"]) == 2
    for texture in scene["textures"]:
        path = Path(texture["path"])
        assert not path.is_absolute()
        assert (out / path).exists(), texture["path"]

    (out / "skinned.json").write_text(json.dumps({"name": "NoParts"}), encoding="utf-8")
    rejected = subprocess.run([str(fury), "merge", str(out / "skinned.json"), str(out / "bad.bin")],
                              cwd=EXAMPLES, capture_output=True, text=True, timeout=180)
    assert rejected.returncode == 1 and "needs a \"parts\" array" in rejected.stderr, rejected.stderr
    (out / "skinned.json").write_text(json.dumps({
        "parts": [{"file": str(PARTS / "mini" / "character-male-a.glb")}]
    }), encoding="utf-8")
    rejected = subprocess.run([str(fury), "merge", str(out / "skinned.json"), str(out / "bad.bin")],
                              cwd=EXAMPLES, capture_output=True, text=True, timeout=180)
    assert rejected.returncode == 1 and "skinned" in rejected.stderr, rejected.stdout + rejected.stderr
    print("static_merge_cli: PASS (groups, transforms, material signatures, vertex colors, textures, skinned rejection)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
