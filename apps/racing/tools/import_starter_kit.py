#!/usr/bin/env python3
"""Makes the racing sample's track, collision shapes, and copied assets from Kenney's
Starter Kit Racing (https://github.com/KenneyNL/Starter-Kit-Racing), a Godot project.

    git clone --depth 1 https://github.com/KenneyNL/Starter-Kit-Racing /tmp/kit
    python3 apps/racing/tools/import_starter_kit.py /tmp/kit

The results are checked in. Run it only to take in a newer version of the kit. In the scene
it replaces the pieces of track and leaves everything else. Its layout of the file is not the
engine's: the tests write the canonical form for you to copy (test_racing_sample.cpp).
"""
import base64
import json
import math
import re
import shutil
import struct
import sys
from pathlib import Path

ASSETS = Path(__file__).resolve().parent.parent / "assets"
SCALE = 0.75  # the GridMap's own scale
CELL = (9.99, 1.0, 9.99)
FLOOR = -0.5  # the GridMap's height
# The mesh library's items, in order. None: its model is no longer in the kit.
ITEMS = ["decoration-empty", "decoration-forest", "decoration-tents", "track-corner",
         "track-finish", None, "track-straight"]
# Godot's numbers for turns about the vertical axis, in degrees.
TURNS = {0: 0.0, 10: 180.0, 16: 90.0, 22: -90.0}
# Shapes in the library, and the pieces of track that use them.
SOLIDS = {"track-corner": "ConcavePolygonShape3D_ftcqc",
          "track-finish": "ConcavePolygonShape3D_oxy43",
          "track-straight": "ConcavePolygonShape3D_oxy43"}
COPIES = {
    "models": ["decoration-empty.glb", "decoration-forest.glb", "decoration-tents.glb",
               "track-corner.glb", "track-finish.glb", "track-straight.glb",
               "vehicle-truck-green.glb", "vehicle-truck-purple.glb", "vehicle-truck-red.glb",
               "vehicle-truck-yellow.glb"],
    "models/Textures": ["colormap.png"],
    "audio": ["engine.ogg", "impact.ogg", "skid.ogg"],
    "sprites": ["smoke.png"],
}


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2) + "\n")


def track(kit):
    """The GridMap's cells as entities, one prefab for each kind of piece."""
    text = (kit / "scenes/main.tscn").read_text()
    numbers = [int(n) for n in
               re.search(r'"cells": PackedInt32Array\(([^)]*)\)', text).group(1).split(",")]
    signed = lambda n: n - 65536 if n >= 32768 else n
    entities = []
    for at in range(0, len(numbers), 3):
        x, y = signed(numbers[at] & 0xFFFF), signed((numbers[at] >> 16) & 0xFFFF)
        z, cell = signed(numbers[at + 1] & 0xFFFF), numbers[at + 2]
        name = ITEMS[cell & 0xFFFF]
        turn = TURNS[(cell >> 16) & 0x1F]
        # Godot centers a piece in its cell.
        place = [round((c + 0.5) * size * SCALE, 4) for c, size in zip((x, y, z), CELL)]
        transform = {"position": {"x": place[0], "y": round(place[1] + FLOOR, 4), "z": place[2]}}
        if turn:
            transform["rotation"] = {"x": 0.0, "y": turn, "z": 0.0}
        entities.append({"Prefab": {"path": f"prefabs/{name}.json"}, "Transform3D": transform})
    return entities


def prefabs():
    for name in filter(None, ITEMS):
        prefab = {"name": name,
                  "Transform3D": {"scale": {"x": SCALE, "y": SCALE, "z": SCALE}},
                  "MeshRenderer": {"mesh": f"models/{name}.glb"}}
        if name in SOLIDS:
            prefab["Collider"] = {"shape": "mesh", "mesh": f"models/{name}-solid.gltf",
                                  "friction": 5.0, "restitution": 0.1}
        write_json(ASSETS / f"prefabs/{name}.json", prefab)


def solids(kit):
    """The library's collision shapes, as models of bare triangles."""
    text = (kit / "models/Library/mesh-library.tscn").read_text()
    for name, shape in SOLIDS.items():
        points = re.search(rf'id="{shape}"\]\ndata = PackedVector3Array\(([^)]*)\)', text).group(1)
        # Godot winds triangles the other way.
        v = [float(p) for p in points.split(",")]
        corners = [tuple(v[i:i + 3]) for i in range(0, len(v), 3)]
        flipped = [corners[t + i] for t in range(0, len(corners), 3) for i in (0, 2, 1)]
        data = b"".join(struct.pack("<3f", *c) for c in flipped)
        uri = "data:application/octet-stream;base64," + base64.b64encode(data).decode()
        write_json(ASSETS / f"models/{name}-solid.gltf", {
            "asset": {"version": "2.0", "generator": "import_starter_kit.py"},
            "scene": 0,
            "scenes": [{"nodes": [0]}],
            "nodes": [{"mesh": 0, "name": name}],
            "meshes": [{"name": name, "primitives": [{"attributes": {"POSITION": 0}}]}],
            "buffers": [{"uri": uri, "byteLength": len(data)}],
            "bufferViews": [{"buffer": 0, "byteLength": len(data)}],
            "accessors": [{"bufferView": 0, "componentType": 5126, "count": len(flipped),
                           "type": "VEC3", "min": [min(c[i] for c in flipped) for i in range(3)],
                           "max": [max(c[i] for c in flipped) for i in range(3)]}],
        })


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    kit = Path(sys.argv[1])
    for folder, names in COPIES.items():
        (ASSETS / folder).mkdir(parents=True, exist_ok=True)
        for name in names:
            shutil.copyfile(kit / folder / name, ASSETS / folder / name)
    shutil.copyfile(kit / "LICENSE", ASSETS.parent / "LICENSE-starter-kit.txt")
    solids(kit)
    prefabs()
    # Only the pieces of track are replaced: the rest of the scene is made by hand.
    path = ASSETS / "scenes/race.json"
    scene = json.loads(path.read_text())
    scene["entities"] = [e for e in scene["entities"] if "Prefab" not in e] + track(kit)
    write_json(path, scene)


if __name__ == "__main__":
    main()
